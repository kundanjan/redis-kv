#include <gtest/gtest.h>

#include <string>

#include "store.hpp"

using kr::Store;

namespace {

int64_t g_now = 1'000'000;
int64_t fakeNow() { return g_now; }

}  // namespace

// Active expiry: the sweep must delete expired keys while leaving live ones
// alone, be resumable across calls (bounded budget style), and eventually
// report "done" after a full pass.
TEST(Expiry, ActiveSweepRemovesExpired) {
  Store s(fakeNow);
  const int N = 200;
  for (int i = 0; i < N; ++i) {
    Store::Entry e;
    e.value = "v" + std::to_string(i);
    if (i % 2 == 0) e.expiresAtMs = g_now + 1000;   // expires soon
    s.set("k" + std::to_string(i), e);
  }
  g_now += 2000;
  EXPECT_EQ(s.expires(), size_t(N / 2));

  // First sweep pass should clean every expired key.
  std::string victim;
  int removed = 0;
  while (s.nextExpired(&victim)) ++removed;
  EXPECT_EQ(removed, N / 2);
  EXPECT_EQ(s.size(), size_t(N / 2));
  EXPECT_EQ(s.expires(), 0u);
  EXPECT_FALSE(s.nextExpired(&victim));  // subsequent passes find nothing
}

TEST(Expiry, ActiveSweepResumesAcrossCalls) {
  Store s(fakeNow);
  for (int i = 0; i < 100; ++i) {
    Store::Entry e;
    e.value = "v";
    e.expiresAtMs = g_now + 500;
    s.set("k" + std::to_string(i), e);
  }
  g_now += 1000;

  // Simulate a budget: stop after a few keys, resume from where we left off.
  int first_batch = 0;
  std::string victim;
  for (int i = 0; i < 7; ++i) {
    if (!s.nextExpired(&victim)) break;
    ++first_batch;
  }
  EXPECT_GT(first_batch, 0);
  EXPECT_LT(first_batch, 100);

  int rest = 0;
  while (s.nextExpired(&victim)) ++rest;
  EXPECT_EQ(first_batch + rest, 100);
  EXPECT_EQ(s.size(), 0u);
}

TEST(Expiry, SweepSkipsLiveKeys) {
  Store s(fakeNow);
  Store::Entry live;
  live.value = "keep";
  s.set("live", live);

  Store::Entry dead;
  dead.value = "drop";
  dead.expiresAtMs = g_now - 1;
  s.set("dead", dead);

  g_now += 1;
  std::string victim;
  ASSERT_TRUE(s.nextExpired(&victim));
  EXPECT_EQ(victim, "dead");

  Store::Entry got;
  EXPECT_TRUE(s.get("live", &got));  // live key untouched
  EXPECT_EQ(got.value, "keep");
}

TEST(Expiry, ResetSweepRestarts) {
  Store s(fakeNow);
  for (int i = 0; i < 50; ++i) {
    Store::Entry e;
    e.value = "v";
    e.expiresAtMs = g_now - 1;
    s.set("k" + std::to_string(i), e);
  }
  std::string victim;
  int removed = 0;
  while (s.nextExpired(&victim)) ++removed;
  EXPECT_EQ(removed, 50);
  s.resetSweep();
  EXPECT_FALSE(s.nextExpired(&victim));
}
