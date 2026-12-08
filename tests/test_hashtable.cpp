#include <gtest/gtest.h>

#include <set>
#include <string>

#include "hashtable.hpp"

using kr::HashTable;

TEST(HashTable, BasicOps) {
  HashTable t;
  EXPECT_EQ(t.size(), 0u);

  EXPECT_FALSE(t.insert("a", "1"));
  EXPECT_TRUE(t.insert("a", "2"));  // replace
  EXPECT_FALSE(t.insert("b", "3"));

  ASSERT_NE(t.find("a"), nullptr);
  EXPECT_EQ(t.find("a")->value, "2");
  ASSERT_NE(t.find("b"), nullptr);
  EXPECT_EQ(t.find("b")->value, "3");
  EXPECT_EQ(t.find("zz"), nullptr);
  EXPECT_TRUE(t.contains("a"));

  EXPECT_TRUE(t.erase("a"));
  EXPECT_FALSE(t.contains("a"));
  EXPECT_FALSE(t.erase("a"));
  EXPECT_TRUE(t.contains("b"));
  EXPECT_EQ(t.size(), 1u);
}

TEST(HashTable, GrowsAndSurvivesManyOps) {
  HashTable t;
  const int N = 200000;
  for (int i = 0; i < N; ++i) {
    const std::string k = "key" + std::to_string(i);
    EXPECT_FALSE(t.insert(k, std::to_string(i * 7)));
  }
  EXPECT_EQ(t.size(), size_t(N));

  for (int i = 0; i < N; ++i) {
    const std::string k = "key" + std::to_string(i);
    const HashTable::Slot* s = t.find(k);
    ASSERT_NE(s, nullptr) << k;
    EXPECT_EQ(s->value, std::to_string(i * 7));
  }

  for (int i = 0; i < N; i += 2) {
    EXPECT_TRUE(t.erase("key" + std::to_string(i)));
  }
  EXPECT_EQ(t.size(), size_t(N / 2));
  for (int i = 1; i < N; i += 2) {
    EXPECT_TRUE(t.contains("key" + std::to_string(i)));
  }
  for (int i = 0; i < N; i += 2) {
    EXPECT_FALSE(t.contains("key" + std::to_string(i)));
  }

  // Reinsert erased keys: table must accept them again.
  for (int i = 0; i < N; i += 2) {
    EXPECT_FALSE(t.insert("key" + std::to_string(i), "again"));
  }
  EXPECT_EQ(t.size(), size_t(N));
}

TEST(HashTable, TombstoneReclamation) {
  HashTable t;
  for (int round = 0; round < 5; ++round) {
    for (int i = 0; i < 1000; ++i) {
      t.insert("k" + std::to_string(i), std::to_string(round));
    }
    for (int i = 0; i < 1000; i += 3) {
      EXPECT_TRUE(t.erase("k" + std::to_string(i)));
    }
    EXPECT_EQ(t.size(), 1000u - 334u);
  }
  EXPECT_LE(t.load_factor(), 0.71);
  // No runaway tombstone accumulation in the steady state (some tombstones
  // are expected if the final operation left an incremental rehash in flight).
  size_t occ = 0, tomb = 0, empty = 0;
  t.debug_stats(occ, tomb, empty);
  EXPECT_LE(double(tomb) / double(occ + tomb + empty), 0.45);
}

TEST(HashTable, TombstoneChurnReclaimedByRehash) {
  HashTable t;
  // Churn: repeatedly insert and delete the same small key set. Live size
  // stays small, so size-driven growth never fires; without tombstone
  // reclamation the table would fill with tombstones.
  double worst_ratio = 0.0;
  for (int round = 0; round < 50; ++round) {
    for (int i = 0; i < 200; ++i) {
      t.insert("ck" + std::to_string(i), "v");
    }
    for (int i = 0; i < 200; ++i) {
      EXPECT_TRUE(t.erase("ck" + std::to_string(i)));
    }
    size_t occ = 0, tomb = 0, empty = 0;
    t.debug_stats(occ, tomb, empty);
    const double ratio = double(tomb) / double(occ + tomb + empty);
    worst_ratio = std::max(worst_ratio, ratio);
  }
  // Tombstones are bounded: reclamation triggers when they exceed ~25% of
  // capacity, so churn never accumulates tombstones without limit. (The
  // bound is not zero because reclamation runs on the next insert after a
  // delete-only tail.)
  EXPECT_LE(worst_ratio, 0.45);
}

TEST(HashTable, IteratorVisitsEveryLiveKeyOnce) {
  HashTable t;
  const int N = 5000;
  for (int i = 0; i < N; ++i) t.insert("k" + std::to_string(i), "v");
  for (int i = 0; i < N; i += 5) t.erase("k" + std::to_string(i));

  std::set<std::string> seen;
  HashTable::Iterator it = t.begin();
  const HashTable::Slot* slot = nullptr;
  while (it.next(slot)) {
    seen.insert(slot->key);
  }
  EXPECT_EQ(seen.size(), t.size());
  EXPECT_EQ(t.size(), size_t(N) - N / 5);
  EXPECT_FALSE(seen.count("k0"));
  EXPECT_TRUE(seen.count("k1"));
}

TEST(HashTable, ClearResets) {
  HashTable t;
  for (int i = 0; i < 1000; ++i) t.insert("k" + std::to_string(i), "v");
  t.clear();
  EXPECT_EQ(t.size(), 0u);
  EXPECT_EQ(t.capacity(), 0u);
  EXPECT_FALSE(t.contains("k0"));
  t.insert("fresh", "x");
  EXPECT_EQ(t.size(), 1u);
  EXPECT_TRUE(t.contains("fresh"));
}
