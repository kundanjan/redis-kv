#include <gtest/gtest.h>

#include <cstdint>

#include "store.hpp"

using kr::Store;

namespace {

int64_t g_now = 1'000'000;
int64_t fakeNow() { return g_now; }

Store makeStore() { return Store(fakeNow); }

}  // namespace

TEST(Store, SetGetOverwrite) {
  Store s = makeStore();
  Store::Entry e;
  e.value = "hello";
  s.set("k", e);

  Store::Entry got;
  ASSERT_TRUE(s.get("k", &got));
  EXPECT_EQ(got.value, "hello");

  e.value = "world";
  s.set("k", e);
  ASSERT_TRUE(s.get("k", &got));
  EXPECT_EQ(got.value, "world");

  EXPECT_EQ(s.size(), 1u);
  EXPECT_FALSE(s.get("missing", &got));
}

TEST(Store, DelExists) {
  Store s = makeStore();
  for (int i = 0; i < 5; ++i) {
    Store::Entry e; e.value = "v";
    s.set("k" + std::to_string(i), e);
  }
  EXPECT_EQ(s.exists({"k0", "k1", "k9"}), 2u);
  EXPECT_EQ(s.del({"k0", "k1", "k2", "k9"}), 3u);
  EXPECT_EQ(s.exists({"k0", "k3", "k4"}), 2u);
  EXPECT_EQ(s.size(), 2u);
}

TEST(Store, LazyExpiryDeletesOnAccess) {
  Store s = makeStore();
  Store::Entry e;
  e.value = "x";
  e.expiresAtMs = g_now + 1000;
  s.set("temp", e);

  // Not yet expired.
  Store::Entry got;
  ASSERT_TRUE(s.get("temp", &got));
  EXPECT_EQ(got.value, "x");

  // Advance past expiry: access must see it as missing and expunge it.
  g_now += 2000;
  EXPECT_FALSE(s.get("temp", &got));
  EXPECT_FALSE(s.get("temp", &got));  // truly gone
  EXPECT_EQ(s.size(), 0u);
  EXPECT_EQ(s.stats().expired_keys, 1u);
}

TEST(Store, ExpireTtlTransitions) {
  Store s = makeStore();
  Store::Entry e;
  e.value = "v";
  s.set("k", e);

  EXPECT_EQ(s.ttl("k"), -1);       // no expiry
  EXPECT_FALSE(s.expire("missing", 100));

  EXPECT_TRUE(s.expire("k", 100));
  EXPECT_EQ(s.ttl("k"), 100);
  g_now += 50'000;
  EXPECT_EQ(s.ttl("k"), 50);
  g_now += 50'001;                 // now past the expiry
  EXPECT_EQ(s.ttl("k"), -2);       // Redis also reports -2 once past expiry

  // Negative/zero EXPIRE deletes immediately.
  s.set("k", e);
  EXPECT_TRUE(s.expire("k", -5));
  EXPECT_EQ(s.ttl("k"), -2);
  EXPECT_EQ(s.size(), 0u);
}

TEST(Store, IncrDecr) {
  Store s = makeStore();
  int64_t out = 0;
  EXPECT_EQ(s.incrby("n", 5, &out), Store::IncrStatus::Ok);
  EXPECT_EQ(out, 5);
  EXPECT_EQ(s.incrby("n", -2, &out), Store::IncrStatus::Ok);
  EXPECT_EQ(out, 3);

  Store::Entry e;
  e.value = "not-a-number";
  s.set("bad", e);
  EXPECT_EQ(s.incrby("bad", 1, &out), Store::IncrStatus::NotInteger);
}

TEST(Store, IncrOverflow) {
  Store s = makeStore();
  Store::Entry e;
  e.value = "9223372036854775807";  // INT64_MAX
  s.set("big", e);
  int64_t out = 0;
  EXPECT_EQ(s.incrby("big", 1, &out), Store::IncrStatus::Overflow);

  e.value = "-9223372036854775808";  // INT64_MIN
  s.set("small", e);
  EXPECT_EQ(s.incrby("small", -1, &out), Store::IncrStatus::Overflow);
}

TEST(Store, IncrPreservesTtl) {
  Store s = makeStore();
  Store::Entry e;
  e.value = "10";
  e.expiresAtMs = g_now + 5000;
  s.set("n", e);

  int64_t out = 0;
  EXPECT_EQ(s.incrby("n", 1, &out), Store::IncrStatus::Ok);
  EXPECT_EQ(out, 11);
  g_now += 3000;
  EXPECT_EQ(s.ttl("n"), 2);  // expiry kept
}

TEST(Store, MemoryEstimateGrowsAndShrinks) {
  Store s = makeStore();
  const size_t base = s.memoryEstimate();          // empty: no table yet
  Store::Entry e;
  e.value = std::string(100, 'x');
  s.set("key", e);
  EXPECT_GT(s.memoryEstimate(), base);

  const size_t with_key = s.memoryEstimate();
  s.del({"key"});
  // The table capacity is kept after deletion, so the estimate falls back to
  // the slot-array overhead but not to zero.
  EXPECT_LT(s.memoryEstimate(), with_key);
  EXPECT_EQ(s.memoryEstimate(), base + 16 * sizeof(kr::HashTable::Slot));
}
