// Minimal C++20-compatible drop-in for the subset of std::expected (C++23) we
// actually use across this repo. Only the operations exercised by the current
// code are implemented:
//
//   - construction from a value or from std_compat::unexpected(err)
//   - operator bool / has_value
//   - operator* / operator-> for the success value
//   - error() to read the failure code
//
// Both T and E are required to be trivially destructible. This matches our
// usage (pointers, uint32_t and esp_err_t = int) and keeps the union dance to
// the bare minimum.

#pragma once

#include <type_traits>
#include <utility>

namespace std_compat {

template <typename E>
class unexpected {
public:
    constexpr explicit unexpected(E err) noexcept : m_error(err) {}
    constexpr const E& error() const noexcept {
        return m_error;
    }

private:
    E m_error;
};

template <typename E>
unexpected(E) -> unexpected<E>;

template <typename T, typename E>
class expected {
    static_assert(std::is_trivially_destructible_v<T>,
                  "std_compat::expected<T,E> requires T to be trivially destructible");
    static_assert(std::is_trivially_destructible_v<E>,
                  "std_compat::expected<T,E> requires E to be trivially destructible");

public:
    constexpr expected(const T& value) noexcept : m_has_value(true), m_value(value) {}
    constexpr expected(T&& value) noexcept : m_has_value(true), m_value(std::move(value)) {}
    constexpr expected(const unexpected<E>& u) noexcept : m_has_value(false), m_error(u.error()) {}

    constexpr bool has_value() const noexcept {
        return m_has_value;
    }
    constexpr explicit operator bool() const noexcept {
        return m_has_value;
    }

    constexpr T& operator*() & noexcept {
        return m_value;
    }
    constexpr const T& operator*() const& noexcept {
        return m_value;
    }
    constexpr T* operator->() noexcept {
        return &m_value;
    }
    constexpr const T* operator->() const noexcept {
        return &m_value;
    }

    constexpr E& error() & noexcept {
        return m_error;
    }
    constexpr const E& error() const& noexcept {
        return m_error;
    }

private:
    bool m_has_value;
    union {
        T m_value;
        E m_error;
    };
};

template <typename E>
class expected<void, E> {
    static_assert(std::is_trivially_destructible_v<E>,
                  "std_compat::expected<void,E> requires E to be trivially destructible");

public:
    constexpr expected() noexcept : m_has_value(true), m_error{} {}
    constexpr expected(const unexpected<E>& u) noexcept : m_has_value(false), m_error(u.error()) {}

    constexpr bool has_value() const noexcept {
        return m_has_value;
    }
    constexpr explicit operator bool() const noexcept {
        return m_has_value;
    }

    constexpr E& error() & noexcept {
        return m_error;
    }
    constexpr const E& error() const& noexcept {
        return m_error;
    }

private:
    bool m_has_value;
    E m_error;
};

} // namespace std_compat
