// Tests of `race`: several searches on as many threads, the first answer stopping the others.
#include <atomic>
#include <cstddef>
#include <stdexcept>
#include <thread>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/core/core.hpp>

namespace {
  // Waits until `flag` is raised, then gives up.
  bool wait_for_stop(logical::stop_flag flag)
  {
    while (!logical::stop_requested(flag)) {
      std::this_thread::yield();
    }
    return false;
  }
} // namespace

TEST(core_race_one_entrant_runs_inline)
{
  const std::thread::id      caller {std::this_thread::get_id()};
  std::thread::id            ran;
  std::atomic<bool>          stop   {false};
  const logical::race_result result {logical::race(1, [&](std::size_t k, logical::stop_flag flag) {
                                                     ran = std::this_thread::get_id();
                                                     return k == 0 && flag == &stop;
                                                   }, &stop)};
  EXPECT(result.answered);
  EXPECT_EQ(result.winner, 0U);
  EXPECT(ran == caller);
}

TEST(core_race_first_answer_stops_the_others)
{
  const logical::race_result result {logical::race(4, [](std::size_t k, logical::stop_flag flag) {
                                                     return k == 2 || wait_for_stop(flag);
                                                   })};
  EXPECT(result.answered);
  EXPECT_EQ(result.winner, 2U);

  // Every entrant answering at once: one of them wins.
  const logical::race_result all {logical::race(3, [](std::size_t /*k*/, logical::stop_flag /*flag*/) { return true; })};
  EXPECT(all.answered);
  EXPECT(all.winner < 3U);

  // None answering.
  const logical::race_result none {logical::race(3, [](std::size_t /*k*/, logical::stop_flag /*flag*/) { return false; })};
  EXPECT(!none.answered);
  EXPECT_EQ(none.winner, 0U);
}

TEST(core_race_caller_stop)
{
  std::atomic<bool> stop    {false};
  std::atomic<int>  waiting {0};
  std::thread       raiser  {[&] {
                               while (waiting.load() < 3) {
                                 std::this_thread::yield();
                               }
                               std::this_thread::sleep_for(std::chrono::milliseconds {20}); // a few polls first
                               stop.store(true);
                             }};
  const logical::race_result result {logical::race(3, [&](std::size_t /*k*/, logical::stop_flag flag) {
                                                     ++waiting;
                                                     return wait_for_stop(flag);
                                                   }, &stop)};
  raiser.join();
  EXPECT(!result.answered);
}

TEST(core_race_failures)
{
  // Two failures: the first is rethrown, after every entrant stopped; the others are stopped by it.
  std::atomic<int> stopped {0};
  EXPECT_THROWS(static_cast<void>(logical::race(4, [&](std::size_t k, logical::stop_flag flag) -> bool {
                                                  if (k < 2) {
                                                    throw std::runtime_error("entrant failed");
                                                  }
                                                  static_cast<void>(wait_for_stop(flag));
                                                  ++stopped;
                                                  return false;
                                                })), std::runtime_error);
  EXPECT_EQ(stopped.load(), 2);
}
