/*!
 * \file id_table.hpp
 * \brief What the layers' tables of distinct things share: a hash mixed a word at a time, and an open-addressing table of
 *        ids whose contents the caller keeps and compares.
 */
#ifndef LOGICAL_CORE_ID_TABLE_HPP
#define LOGICAL_CORE_ID_TABLE_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace logical {

  namespace detail {

    //! \brief No id: what `id_table::find` answers for what is not there.
    inline constexpr std::uint32_t no_id {~std::uint32_t {0}};

    //! \brief Mixes `v` into the hash `h` (never 0 for a non-zero start).
    [[nodiscard]] constexpr std::uint64_t mix(std::uint64_t h,
                                              std::uint64_t v) noexcept
    {
      h  = (h ^ v) * 0x9E3779B97F4A7C15ULL;
      h ^= h >> 32U;
      return h;
    }

    //! \brief The hash of a string.
    [[nodiscard]] constexpr std::uint64_t hash_text(std::string_view text) noexcept
    {
      std::uint64_t h {0x84222325CBF29CE4ULL};
      for (const char c : text) {
        h = mix(h, static_cast<unsigned char>(c));
      }
      return h;
    }

    /*!
     * \brief An open-addressing set of ids keyed by 64-bit hashes; the caller confirms a candidate's content.
     *
     *        `find` walks the probe sequence of a hash and hands each id met to `same`, which compares contents (so
     *        a full 64-bit hash collision costs nothing but a comparison).
     */
    class id_table
    {
    public:

      //! \brief The id filed under `hash` that `same` accepts, or `no_id`.
      template <typename Same>
      [[nodiscard]] constexpr std::uint32_t find(std::uint64_t hash,
                                                 Same          same) const
      {
        if (ids_.empty()) {
          return no_id;
        }
        const std::size_t mask {ids_.size() - 1};
        for (std::size_t s {static_cast<std::size_t>(hash) & mask}; ids_[s] != no_id; s = (s + 1) & mask) {
          if (same(ids_[s])) {
            return ids_[s];
          }
        }
        return no_id;
      }

      //! \brief Files `id` under `hash` (not checking for duplicates).
      constexpr void insert(std::uint64_t hash,
                            std::uint32_t id)
      {
        if (2 * (used_ + 1) > ids_.size()) {
          grow();
        }
        place(hash, id);
        ++used_;
      }

    private:

      constexpr void place(std::uint64_t hash,
                           std::uint32_t id)
      {
        const std::size_t mask {ids_.size() - 1};
        std::size_t       s    {static_cast<std::size_t>(hash) & mask};
        while (ids_[s] != no_id) {
          s = (s + 1) & mask;
        }
        ids_[s]    = id;
        hashes_[s] = hash;
      }

      constexpr void grow()
      {
        std::vector<std::uint32_t>       old_ids    {std::move(ids_)};
        const std::vector<std::uint64_t> old_hashes {std::move(hashes_)};
        ids_.assign(old_ids.empty() ? std::size_t {16} : 2 * old_ids.size(), no_id);
        hashes_.assign(ids_.size(), 0);
        for (std::size_t k {0}; k < old_ids.size(); ++k) {
          if (old_ids[k] != no_id) {
            place(old_hashes[k], old_ids[k]);
          }
        }
      }

      std::vector<std::uint32_t> ids_;      // a power of two of them, or none before the first
      std::vector<std::uint64_t> hashes_;
      std::size_t                used_   {0};
    };
  } // namespace detail
} // namespace logical

#endif // LOGICAL_CORE_ID_TABLE_HPP
