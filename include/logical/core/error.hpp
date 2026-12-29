/*!
 * \file logical/core/error.hpp
 * \brief The library's exceptions: each is an `logical::error` and the standard exception that names its kind.
 *
 *        Its one key idea: `catch (const logical::error&)` takes everything the library throws, while a handler of the
 *        standard type still takes what it took. Only `std::bad_alloc` and `std::system_error` pass as they are.
 *
 *        Written by SciForge's tools/sync_core.py from core/error.hpp: change it there.
 */
#ifndef LOGICAL_CORE_ERROR_HPP
#define LOGICAL_CORE_ERROR_HPP

#include <stdexcept>
#include <string>

namespace logical {

  //! \brief What every exception of the library is, beside its standard base. Not a `std::exception`: the standard base is.
  class error
  {
  public:

    virtual ~error() = default;

    //! \brief The message. \return The message, as `std::exception::what` gives it.
    [[nodiscard]] virtual const char* what() const noexcept = 0;

  protected:

    error()                        = default;
    error(const error&)            = default;
    error(error&&)                 = default;
    error& operator=(const error&) = default;
    error& operator=(error&&)      = default;
  };

  //! \brief The standard exception `Std`, an `logical::error` too. \tparam Std A standard exception with a message.
  template <typename Std>
  class tagged : public Std, public error
  {
  public:

    using Std::Std;

    //! \brief The message, for both bases. \return The message.
    [[nodiscard]] const char* what() const noexcept override
    {
      return Std::what();
    }
  };

  // NumericAL's names, and more in their manner. Not the standard names: a class derived from `tagged<std::invalid_argument>`
  // would read `invalid_argument` as the standard class, its base's own name for itself.
  using argument_error = tagged<std::invalid_argument>; //!< An argument outside what the function takes.
  using index_error    = tagged<std::out_of_range>;     //!< An index past its sequence.
  using size_error     = tagged<std::length_error>;     //!< A size past a limit.
  using value_error    = tagged<std::domain_error>;     //!< A value outside the function's domain.
  using large_error    = tagged<std::overflow_error>;   //!< A result its type cannot hold.
  using exponent_error = tagged<std::range_error>;      //!< An exponent past its range.
  using state_error    = tagged<std::logic_error>;      //!< A call out of order.
  using run_error      = tagged<std::runtime_error>;    //!< A failure that no argument explains.
} // namespace logical

#endif // LOGICAL_CORE_ERROR_HPP
