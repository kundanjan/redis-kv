#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kr {

// Open-addressing hash table with quadratic probing, tombstone deletion and
// *incremental* rehashing: when the table needs to grow, a second table is
// allocated and a few entries are migrated on every subsequent operation, so a
// resize never blocks the event loop for a long time.
class HashTable {
 public:
  struct Slot {
    enum State : uint8_t { kEmpty = 0, kOccupied = 1, kTombstone = 2 };
    State state = kEmpty;
    uint64_t hash = 0;
    std::string key;
    std::string value;
    int64_t expiresAtMs = -1;  // -1 => no expiry
  };

  HashTable() = default;
  HashTable(const HashTable&) = delete;
  HashTable& operator=(const HashTable&) = delete;

  // Returns true if the key already existed (its value was replaced).
  bool insert(const std::string& key, std::string value, int64_t expiresAtMs = -1);
  bool erase(const std::string& key);
  bool contains(const std::string& key) const;
  const Slot* find(const std::string& key) const;

  size_t size() const { return size_; }
  size_t capacity() const { return primary_.size() + secondary_.size(); }
  size_t tombstones() const { return tombstones_; }
  bool rehashing() const { return rehashing_; }
  double load_factor() const {
    return primary_.empty() ? 0.0 : double(size_) / double(primary_.size());
  }

  void clear();
  void debug_stats(size_t& occupied, size_t& tombstones, size_t& empty) const;

  // Complete any in-flight incremental rehash synchronously. Call before
  // starting a long sweep: the sweep mutates the table only through erases,
  // but erases can advance migration and trigger the mid-pass swap that would
  // invalidate an iterator's position. A finished rehash makes the table
  // geometry stable for the whole pass.
  void finishRehash();

  // Forward-only iterator over all live entries (primary, then secondary).
  // Safe to use while the table is only being erased (sweep); it is not safe
  // across insert/grow operations. next() returns the slot pointer without
  // copying the key (the caller copies only if it needs to act on the key).
  class Iterator {
   public:
    explicit Iterator(const HashTable* t = nullptr) : table_(t) {}
    bool next(const Slot*& slot);
   private:
    const HashTable* table_;
    size_t probe_ = 0;
  };
  Iterator begin() const { return Iterator(this); }

 private:
  static constexpr double kMaxLoad = 0.70;
  static constexpr size_t kMigratePerOp = 8;
  static constexpr size_t kInitialCap = 16;
  static constexpr size_t kNpos = size_t(-1);

  static uint64_t hashKey(const std::string& key);
  size_t locate(const std::vector<Slot>& t, uint64_t h, const std::string& key) const;
  bool insertInto(std::vector<Slot>& t, Slot&& slot);
  void maybeGrow();
  void migrateStep(size_t n);

  std::vector<Slot> primary_;      // "old" table while rehashing
  std::vector<Slot> secondary_;     // "new" table while rehashing
  size_t size_ = 0;
  size_t tombstones_ = 0;
  size_t migrate_from_ = 0;
  bool rehashing_ = false;
};

}  // namespace kr
