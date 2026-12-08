#include "hashtable.hpp"

namespace kr {

namespace {
constexpr uint64_t kSeed = 0x9ae16a3b2f90404fULL;

uint64_t splitmix64(uint64_t x) {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

// FNV-1a over bytes, then a final avalanche -> reasonable distribution for
// short keys (Redis-style keys are usually tiny).
uint64_t hashBytes(const std::string& key) {
  uint64_t h = kSeed;
  for (unsigned char c : key) {
    h ^= c;
    h *= 0x100000001b3ULL;
  }
  return splitmix64(h);
}
}  // namespace

uint64_t HashTable::hashKey(const std::string& key) { return hashBytes(key); }

size_t HashTable::locate(const std::vector<Slot>& t, uint64_t h,
                         const std::string& key) const {
  if (t.empty()) return kNpos;
  const size_t mask = t.size() - 1;
  for (size_t i = 0; i < t.size(); ++i) {
    const size_t idx = (h + i + (i * i) / 2) & mask;  // quadratic probing
    const Slot& s = t[idx];
    if (s.state == Slot::kEmpty) return kNpos;
    if (s.state == Slot::kOccupied && s.hash == h && s.key == key) return idx;
  }
  return kNpos;
}

bool HashTable::insertInto(std::vector<Slot>& t, Slot&& slot) {
  if (t.empty()) return false;
  const size_t mask = t.size() - 1;
  const uint64_t h = slot.hash;
  const std::string& key = slot.key;
  for (size_t i = 0; i < t.size(); ++i) {
    const size_t idx = (h + i + (i * i) / 2) & mask;
    Slot& s = t[idx];
    if (s.state == Slot::kEmpty || s.state == Slot::kTombstone) {
      if (s.state == Slot::kTombstone) --tombstones_;
      s = std::move(slot);
      return true;
    }
    if (s.state == Slot::kOccupied && s.hash == h && s.key == key) return false;
  }
  return false;  // table saturated (should not happen: load factor is bounded)
}

void HashTable::maybeGrow() {
  if (rehashing_) return;
  if (primary_.empty()) {
    primary_.assign(kInitialCap, Slot());
    return;
  }
  const size_t live = size_ + 1;
  const size_t cap = primary_.size();
  if (live > static_cast<size_t>(kMaxLoad * double(cap))) {
    // Grow: double the table.
    secondary_.assign(cap * 2, Slot());
    migrate_from_ = 0;
    rehashing_ = true;
    return;
  }
  if (tombstones_ * 4 > cap) {
    // Tombstones have accumulated (churn workload) but live size is small:
    // rehash into a same-size table to reclaim them. The incremental
    // migration path clears tombstones for free on swap.
    secondary_.assign(cap, Slot());
    migrate_from_ = 0;
    rehashing_ = true;
  }
}

void HashTable::migrateStep(size_t n) {
  while (rehashing_ && n-- > 0) {
    if (migrate_from_ >= primary_.size()) break;
    Slot& s = primary_[migrate_from_++];
    if (s.state == Slot::kOccupied) {
      Slot moved;
      moved.state = Slot::kOccupied;
      moved.hash = s.hash;
      moved.key = std::move(s.key);
      moved.value = std::move(s.value);
      moved.expiresAtMs = s.expiresAtMs;
      insertInto(secondary_, std::move(moved));
      // IMPORTANT: mark the vacated slot as a tombstone, NOT empty. Lookup
      // stops at the first empty slot, so clearing it here would sever the
      // probe chain and strand any non-migrated entries that hash behind it.
      s.state = Slot::kTombstone;
      ++tombstones_;
    }
    if (migrate_from_ == primary_.size()) {
      primary_.swap(secondary_);
      secondary_.clear();
      rehashing_ = false;
      migrate_from_ = 0;
      tombstones_ = 0;
      return;
    }
  }
}

bool HashTable::insert(const std::string& key, std::string value,
                       int64_t expiresAtMs) {
  maybeGrow();
  const uint64_t h = hashKey(key);

  size_t pIdx = locate(primary_, h, key);
  if (pIdx != kNpos) {
    primary_[pIdx].value = std::move(value);
    primary_[pIdx].expiresAtMs = expiresAtMs;
    return true;
  }

  Slot ns;
  ns.state = Slot::kOccupied;
  ns.hash = h;
  ns.key = key;
  ns.value = std::move(value);
  ns.expiresAtMs = expiresAtMs;

  if (rehashing_) {
    size_t sIdx = locate(secondary_, h, key);
    if (sIdx != kNpos) {
      secondary_[sIdx].value = std::move(ns.value);
      secondary_[sIdx].expiresAtMs = expiresAtMs;
      return true;
    }
    if (!insertInto(secondary_, std::move(ns))) {
      secondary_.resize(secondary_.size() * 2);
      insertInto(secondary_, std::move(ns));
    }
  } else {
    insertInto(primary_, std::move(ns));
  }
  ++size_;
  migrateStep(kMigratePerOp);
  return false;
}

void HashTable::finishRehash() {
  while (rehashing_) migrateStep(SIZE_MAX);
}

bool HashTable::erase(const std::string& key) {
  const uint64_t h = hashKey(key);
  size_t pIdx = locate(primary_, h, key);
  if (pIdx != kNpos) {
    Slot& s = primary_[pIdx];
    s.state = Slot::kTombstone;
    s.hash = 0;
    s.key.clear();
    s.value.clear();
    s.expiresAtMs = -1;
    ++tombstones_;
    --size_;
    migrateStep(kMigratePerOp);
    return true;
  }
  if (rehashing_) {
    size_t sIdx = locate(secondary_, h, key);
    if (sIdx != kNpos) {
      // Also a tombstone, never empty: same probe-chain argument as for
      // migration out of the primary table.
      secondary_[sIdx].state = Slot::kTombstone;
      secondary_[sIdx].hash = 0;
      secondary_[sIdx].key.clear();
      secondary_[sIdx].value.clear();
      secondary_[sIdx].expiresAtMs = -1;
      ++tombstones_;
      --size_;
      migrateStep(kMigratePerOp);
      return true;
    }
  }
  return false;
}

const HashTable::Slot* HashTable::find(const std::string& key) const {
  const uint64_t h = hashKey(key);
  size_t pIdx = locate(primary_, h, key);
  if (pIdx != kNpos) return &primary_[pIdx];
  if (rehashing_) {
    size_t sIdx = locate(secondary_, h, key);
    if (sIdx != kNpos) return &secondary_[sIdx];
  }
  return nullptr;
}

bool HashTable::contains(const std::string& key) const { return find(key) != nullptr; }

void HashTable::clear() {
  primary_.clear();
  secondary_.clear();
  size_ = 0;
  tombstones_ = 0;
  migrate_from_ = 0;
  rehashing_ = false;
}

void HashTable::debug_stats(size_t& occupied, size_t& tombstones,
                            size_t& empty) const {
  occupied = tombstones = empty = 0;
  auto count = [&](const std::vector<Slot>& t) {
    for (const Slot& s : t) {
      switch (s.state) {
        case Slot::kOccupied: ++occupied; break;
        case Slot::kTombstone: ++tombstones; break;
        default: ++empty; break;
      }
    }
  };
  count(primary_);
  count(secondary_);
}

bool HashTable::Iterator::next(const Slot*& slot) {
  const std::vector<Slot>& p = table_->primary_;
  while (probe_ < p.size()) {
    const Slot& s = p[probe_++];
    if (s.state == Slot::kOccupied) { slot = &s; return true; }
  }
  const std::vector<Slot>& sec = table_->secondary_;
  while (probe_ < p.size() + sec.size()) {
    const Slot& s = sec[probe_ - p.size()];
    ++probe_;
    if (s.state == Slot::kOccupied) { slot = &s; return true; }
  }
  return false;
}

}  // namespace kr
