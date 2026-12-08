#include "store.hpp"

#include <chrono>

#include "util.hpp"

namespace kr {

int64_t Store::realNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void Store::evictExpired(const std::string& key) {
  if (table_.erase(key)) {
    if (expirable_count_ > 0) --expirable_count_;
    ++stats_.expired_keys;
  }
}

bool Store::get(const std::string& key, Entry* out) {
  const HashTable::Slot* s = table_.find(key);
  if (!s) { ++stats_.keyspace_misses; return false; }
  if (isExpired(*s)) {
    evictExpired(key);
    ++stats_.keyspace_misses;
    return false;
  }
  ++stats_.keyspace_hits;
  out->value = s->value;
  out->expiresAtMs = s->expiresAtMs;
  return true;
}

void Store::set(const std::string& key, Entry e) {
  const HashTable::Slot* old = table_.find(key);
  bool had_expiry = old && old->expiresAtMs >= 0;
  bool new_expiry = e.expiresAtMs >= 0;
  if (had_expiry && !new_expiry) --expirable_count_;
  if (!had_expiry && new_expiry) ++expirable_count_;

  if (old) {
    if (e.value.size() >= old->value.size())
      estimate_ += e.value.size() - old->value.size();
    else
      estimate_ -= old->value.size() - e.value.size();
  } else {
    estimate_ += key.size() + e.value.size();
  }
  table_.insert(key, std::move(e.value), e.expiresAtMs);
}

size_t Store::del(const std::vector<std::string>& keys) {
  size_t removed = 0;
  for (const std::string& key : keys) {
    const HashTable::Slot* s = table_.find(key);
    if (!s) continue;
    if (isExpired(*s)) { evictExpired(key); continue; }
    if (s->expiresAtMs >= 0) --expirable_count_;
    estimate_ -= key.size() + s->value.size();
    table_.erase(key);
    ++removed;
  }
  return removed;
}

size_t Store::exists(const std::vector<std::string>& keys) {
  size_t present = 0;
  for (const std::string& key : keys) {
    const HashTable::Slot* s = table_.find(key);
    if (!s) continue;
    if (isExpired(*s)) { evictExpired(key); continue; }
    ++present;
  }
  return present;
}

bool Store::expire(const std::string& key, int64_t seconds) {
  const HashTable::Slot* s = table_.find(key);
  if (!s) return false;
  if (isExpired(*s)) { evictExpired(key); return false; }
  if (seconds <= 0) {
    if (s->expiresAtMs >= 0) --expirable_count_;
    estimate_ -= key.size() + s->value.size();
    table_.erase(key);
    return true;
  }
  const int64_t at = nowMs() + seconds * 1000;
  if (s->expiresAtMs < 0) ++expirable_count_;
  const_cast<HashTable::Slot*>(s)->expiresAtMs = at;
  return true;
}

int64_t Store::ttl(const std::string& key) const {
  const HashTable::Slot* s = table_.find(key);
  if (!s) return -2;
  if (s->expiresAtMs >= 0 && nowMs() >= s->expiresAtMs) return -2;
  if (s->expiresAtMs < 0) return -1;
  const int64_t remaining = s->expiresAtMs - nowMs();
  const int64_t secs = (remaining + 500) / 1000;  // round to nearest second
  return secs > 0 ? secs : 0;
}

Store::IncrStatus Store::incrby(const std::string& key, int64_t delta,
                                int64_t* out) {
  Entry e;
  if (!get(key, &e)) {
    // Missing (or expired, already lazily removed): treat as zero.
    e.value = "0";
  }
  int64_t cur = 0;
  if (!parseInt64Strict(e.value, cur)) return IncrStatus::NotInteger;

  __int128 sum = (__int128)cur + delta;
  if (sum > (__int128)INT64_MAX || sum < (__int128)INT64_MIN)
    return IncrStatus::Overflow;

  const int64_t result = (int64_t)sum;
  *out = result;
  Entry updated;
  updated.value = std::to_string(result);
  updated.expiresAtMs = e.expiresAtMs;  // INCR preserves TTL
  set(key, std::move(updated));
  return IncrStatus::Ok;
}

void Store::resetSweep() {
  sweep_started_ = false;
  sweep_iter_ = HashTable::Iterator(nullptr);
}

int Store::sweepStep(size_t max_checks, std::string* victim) {
  if (!sweep_started_) {
    // A sweep pass must run against a single, stable table: advance any
    // in-flight incremental rehash to completion before starting, otherwise
    // the mid-pass table swap can strand unscanned entries behind the cursor.
    table_.finishRehash();
    sweep_iter_ = table_.begin();
    sweep_started_ = true;
  }
  size_t checks = 0;
  const HashTable::Slot* slot = nullptr;
  while (checks < max_checks && sweep_iter_.next(slot)) {
    ++checks;
    if (isExpired(*slot)) {
      *victim = slot->key;  // copy only when the key is actually removed
      evictExpired(*victim);
      return 1;
    }
  }
  if (checks < max_checks) {
    // The iterator ran out: a full pass completed.
    sweep_started_ = false;
    sweep_iter_ = HashTable::Iterator(nullptr);
    return -1;
  }
  return 0;  // budget reached; continue from the same position next tick
}

void Store::flushAll() {
  table_.clear();
  expirable_count_ = 0;
  estimate_ = 0;
  resetSweep();
}

}  // namespace kr
