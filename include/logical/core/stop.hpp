/*!
 * \file stop.hpp
 * \brief The stop flag every long search polls, so that another thread (a Ctrl-C handler, a time limit) can end it.
 */
#ifndef LOGICAL_CORE_STOP_HPP
#define LOGICAL_CORE_STOP_HPP

#include <atomic>
#include <cstdint>

namespace logical {

  /*! \brief A flag another thread may set to ask a running search to stop.
   *
   * \details A search entry point (e.g. `solve`, `next`, `evaluate`) polls this
   * flag every `stop_poll_interval` units of work. If the flag is `nullptr`, it is
   * never read (a no-op in constant evaluation). The flag is read with
   * `memory_order_relaxed` to avoid synchronization overhead; it is the caller's
   * responsibility to publish changes to this atomic from other threads
   * (typically via release semantics in an interrupt request).
   */
  using stop_flag = const std::atomic<bool>*;

  //! \brief The number of work units (conflicts, nodes, inferences, rounds) between polls of a stop flag.
  inline constexpr std::uint64_t stop_poll_interval {256};

  /*! \brief Whether a stop flag requests termination.
   *
   * \param flag The flag to check; `nullptr` means no flag.
   * \return True if `flag` is not `nullptr` and `flag->load(memory_order_relaxed)` is true.
   *
   * \details This helper is used at every poll point. When `flag` is `nullptr`, the check
   * is a compile-time constant (true in constexpr context, never reads the atomic), so
   * constant evaluation completes without an atomic operation.
   */
  [[nodiscard]] constexpr bool stop_requested(stop_flag flag) noexcept
  {
    return flag != nullptr && flag->load(std::memory_order_relaxed);
  }
} // namespace logical

#endif
