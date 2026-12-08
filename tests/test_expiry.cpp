#include <gtest/gtest.h>

#include <string>

#include "store.hpp"

using kr::Store;

namespace {

int64_t g_now = 1'000'000;
int64_t fakeNow() { return g_now; }

// Drain the active sweep completely. sweepStep returns 1 while it evicts,
// 0 if the check budget is exhausted (scan continues next call), -1 when a
// full pass completes.
int drainSweep(Store& s, size_t max_checks = 1000000) {
  std::string victim;
  int removed = 0;
  for (;;) {
    const int r = s.sweepStep(max_checks, &victim);
    if (r == 1) { ++removed; continue; }
    EXPECT_EQ(r, -1);  // must terminate with a completed pass
    break;
  }
  return removed;
}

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
  EXPECT_EQ(drainSweep(s), N / 2);
  EXPECT_EQ(s.size(), size_t(N / 2));
  EXPECT_EQ(s.expires(), 0u);

  std::string victim;
  EXPECT_EQ(s.sweepStep(1000000, &victim), -1);  // subsequent passes find nothing
}

TEST(Expiry, ActiveSweepIsBudgetBounded) {
  Store s(fakeNow);
  const int N = 100;
  for (int i = 0; i < N; ++i) {
    Store::Entry e;
    e.value = "v";
    e.expiresAtMs = g_now + 500;
    s.set("k" + std::to_string(i), e);
  }
  g_now += 1000;

  // A tiny budget scans at most a few slots per call: it must evict at most
  // max_checks keys (each eviction stops the call), and return 0 when the
  // budget is hit rather than completing a pass.
  std::string victim;
  int first_batch = 0;
  for (int i = 0; i < 7; ++i) {
    const int r = s.sweepStep(4, &victim);
    if (r == 1) { ++first_batch; continue; }
    EXPECT_EQ(r, 0);  // budget exhausted, not pass-complete
    break;
  }
  EXPECT_EQ(first_batch, 7);  // one eviction per call, budget of 4 slots each

  // Resuming drains the rest.
  const int rest = drainSweep(s);
  EXPECT_EQ(first_batch + rest, N);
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
  EXPECT_EQ(s.sweepStep(1000000, &victim), 1);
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
  EXPECT_EQ(drainSweep(s), 50);
  s.resetSweep();
  std::string victim;
  EXPECT_EQ(s.sweepStep(1000000, &victim), -1);
}
