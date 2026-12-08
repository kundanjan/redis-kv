#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "hashtable.hpp"

namespace kr {

struct StoreStats {
  uint64_t keyspace_hits = 0;
  uint64_t keyspace_misses = 0;
  uint64_t expired_keys = 0;
  uint64_t active_sweeps = 0;
};

// The in-memory dataset. Backed by the custom HashTable. Expiry is lazy (an
// expired key is deleted on access) plus active (periodic bounded sweeps via
// nextExpired()).
class Store {
 public:
  using Clock = int64_t (*)();  // returns milliseconds since epoch
  static int64_t realNowMs();

  explicit Store(Clock clock = nullptr) : clock_(clock ? clock : realNowMs) {}

  struct Entry {
    std::string value;
    int64_t expiresAtMs = -1;  // -1 => no expiry
  };

  // Lazy-expiring lookups. Returns false if the key is absent *or* expired
  // (in which case it is expunged).
  bool get(const std::string& key, Entry* out);
  void set(const std::string& key, Entry e);

  // Returns the number of keys actually removed (expired keys count as absent).
  size_t del(const std::vector<std::string>& keys);
  size_t exists(const std::vector<std::string>& keys);

  // Returns true if the key got a (possibly immediate) expiry. Seconds <= 0
  // delete the key immediately, matching Redis semantics.
  bool expire(const std::string& key, int64_t seconds);
  int64_t ttl(const std::string& key) const;  // -2 missing, -1 no expiry

  enum class IncrStatus { Ok, NotInteger, Overflow };
  IncrStatus incrby(const std::string& key, int64_t delta, int64_t* out);

  // Active expiry, called by the event loop's timer. Scans at most
  // max_checks slots, keeping the scan position between calls.
  // Returns:  1 -> an expired key was evicted (victim filled)
  //           0 -> budget used up, scan continues next call
  //          -1 -> a full pass completed without reaching the budget
  int sweepStep(size_t max_checks, std::string* victim);
  void resetSweep();

  void flushAll();

  size_t size() const { return table_.size(); }
  size_t expires() const { return expirable_count_; }
  // O(1) approximation of used bytes (slot overhead + key/value bytes).
  size_t memoryEstimate() const { return estimate_ + table_.capacity() * sizeof(HashTable::Slot); }

  const StoreStats& stats() const { return stats_; }
  StoreStats& stats() { return stats_; }

 private:
  int64_t nowMs() const { return clock_ ? clock_() : realNowMs(); }
  bool isExpired(const HashTable::Slot& s) const {
    return s.expiresAtMs >= 0 && nowMs() >= s.expiresAtMs;
  }
  void evictExpired(const std::string& key);

  HashTable table_;
  size_t expirable_count_ = 0;
  size_t estimate_ = 0;  // sum of key+value bytes
  Clock clock_;
  bool sweep_started_ = false;
  HashTable::Iterator sweep_iter_{nullptr};
  StoreStats stats_;
};

}  // namespace kr
