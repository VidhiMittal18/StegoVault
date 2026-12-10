#pragma once

#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace stego {

enum class ErrorCode {
    invalid_argument,
    invalid_image,
    unsupported_format,
    insufficient_capacity,
    not_a_stego_image,
    authentication_failed,
    compression_failed,
    cryptographic_failure,
    io_error,
    resource_limit
};

struct Error {
    ErrorCode code;
    std::string message;
};

template <typename T> class [[nodiscard]] Result {
  public:
    Result(T value) : value_(std::move(value)) {}
    Result(Error error) : value_(std::move(error)) {}

    [[nodiscard]] bool has_value() const noexcept {
        return std::holds_alternative<T>(value_);
    }

    explicit operator bool() const noexcept {
        return has_value();
    }

    [[nodiscard]] T& value() & {
        return std::get<T>(value_);
    }

    [[nodiscard]] const T& value() const& {
        return std::get<T>(value_);
    }

    [[nodiscard]] T&& value() && {
        return std::get<T>(std::move(value_));
    }

    [[nodiscard]] Error& error() & {
        return std::get<Error>(value_);
    }

    [[nodiscard]] const Error& error() const& {
        return std::get<Error>(value_);
    }

  private:
    std::variant<T, Error> value_;
};

template <> class [[nodiscard]] Result<void> {
  public:
    Result() = default;
    Result(Error error) : error_(std::move(error)) {}

    [[nodiscard]] bool has_value() const noexcept {
        return !error_.has_value();
    }

    explicit operator bool() const noexcept {
        return has_value();
    }

    [[nodiscard]] Error& error() & {
        return error_.value();
    }

    [[nodiscard]] const Error& error() const& {
        return error_.value();
    }

  private:
    std::optional<Error> error_;
};

} // namespace stego
