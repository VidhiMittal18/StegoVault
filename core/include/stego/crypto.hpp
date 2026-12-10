#pragma once

#include "stego/errors.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace stego {

class SecureBuffer {
  public:
    SecureBuffer() noexcept = default;
    ~SecureBuffer();
    SecureBuffer(const SecureBuffer&) = delete;
    SecureBuffer& operator=(const SecureBuffer&) = delete;
    SecureBuffer(SecureBuffer&& other) noexcept;
    SecureBuffer& operator=(SecureBuffer&& other) noexcept;

    [[nodiscard]] static Result<SecureBuffer> allocate(std::size_t size);
    [[nodiscard]] std::span<std::uint8_t> bytes() noexcept {
        return {data_, size_};
    }
    [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept {
        return {data_, size_};
    }

  private:
    SecureBuffer(std::uint8_t* data, std::size_t size) noexcept : data_(data), size_(size) {}
    void clear() noexcept;

    std::uint8_t* data_{nullptr};
    std::size_t size_{0U};
};

struct PayloadKeys {
    PayloadKeys(SecureBuffer key, std::array<std::uint8_t, 32U> seed)
        : encryption_key(std::move(key)), placement_seed(seed) {}
    ~PayloadKeys();
    PayloadKeys(const PayloadKeys&) = delete;
    PayloadKeys& operator=(const PayloadKeys&) = delete;
    PayloadKeys(PayloadKeys&& other) noexcept;
    PayloadKeys& operator=(PayloadKeys&& other) noexcept;

    SecureBuffer encryption_key;
    std::array<std::uint8_t, 32U> placement_seed{};
};

[[nodiscard]] Result<PayloadKeys> derive_payload_keys(std::span<const std::uint8_t> password,
                                                      std::span<const std::uint8_t, 16U> salt);

[[nodiscard]] Result<std::vector<std::uint8_t>> encrypt_authenticated(
    std::span<const std::uint8_t> plaintext, std::span<const std::uint8_t> associated_data,
    std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 24U> nonce);

[[nodiscard]] Result<std::vector<std::uint8_t>> decrypt_authenticated(
    std::span<const std::uint8_t> ciphertext, std::span<const std::uint8_t> associated_data,
    std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 24U> nonce);

[[nodiscard]] Result<void> fill_random(std::span<std::uint8_t> output);

} // namespace stego
