#include "stego/crypto.hpp"

#include <limits>
#include <new>
#include <sodium.h>
#include <string>

namespace stego {
namespace {

[[nodiscard]] Result<void> initialize_sodium() {
    if (sodium_init() < 0) {
        return Error{ErrorCode::cryptographic_failure, "Unable to initialize the crypto provider."};
    }
    return {};
}

} // namespace

SecureBuffer::~SecureBuffer() {
    clear();
}

SecureBuffer::SecureBuffer(SecureBuffer&& other) noexcept : data_(other.data_), size_(other.size_) {
    other.data_ = nullptr;
    other.size_ = 0U;
}

SecureBuffer& SecureBuffer::operator=(SecureBuffer&& other) noexcept {
    if (this != &other) {
        clear();
        data_ = other.data_;
        size_ = other.size_;
        other.data_ = nullptr;
        other.size_ = 0U;
    }
    return *this;
}

PayloadKeys::~PayloadKeys() {
    sodium_memzero(placement_seed.data(), placement_seed.size());
}

PayloadKeys::PayloadKeys(PayloadKeys&& other) noexcept
    : encryption_key(std::move(other.encryption_key)), placement_seed(other.placement_seed) {
    sodium_memzero(other.placement_seed.data(), other.placement_seed.size());
}

PayloadKeys& PayloadKeys::operator=(PayloadKeys&& other) noexcept {
    if (this != &other) {
        sodium_memzero(placement_seed.data(), placement_seed.size());
        encryption_key = std::move(other.encryption_key);
        placement_seed = other.placement_seed;
        sodium_memzero(other.placement_seed.data(), other.placement_seed.size());
    }
    return *this;
}

void SecureBuffer::clear() noexcept {
    if (data_ != nullptr) {
        sodium_memzero(data_, size_);
        sodium_free(data_);
        data_ = nullptr;
        size_ = 0U;
    }
}

Result<SecureBuffer> SecureBuffer::allocate(std::size_t size) {
    if (size == 0U) {
        return Error{ErrorCode::invalid_argument, "Secure buffer size must be positive."};
    }
    auto initialized = initialize_sodium();
    if (!initialized) {
        return initialized.error();
    }
    auto* memory = static_cast<std::uint8_t*>(sodium_malloc(size));
    if (memory == nullptr) {
        return Error{ErrorCode::resource_limit, "Unable to allocate protected key memory."};
    }
    return SecureBuffer{memory, size};
}

Result<PayloadKeys> derive_payload_keys(std::span<const std::uint8_t> password,
                                        std::span<const std::uint8_t, 16U> salt) {
    if (password.empty()) {
        return Error{ErrorCode::invalid_argument, "Password must not be empty."};
    }
    auto initialized = initialize_sodium();
    if (!initialized) {
        return initialized.error();
    }

    auto master_result = SecureBuffer::allocate(crypto_kdf_KEYBYTES);
    if (!master_result) {
        return master_result.error();
    }
    SecureBuffer master = std::move(master_result).value();
    const int derive_status =
        crypto_pwhash(master.bytes().data(), master.bytes().size(),
                      reinterpret_cast<const char*>(password.data()),
                      static_cast<unsigned long long>(password.size()), salt.data(),
                      crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
                      crypto_pwhash_ALG_ARGON2ID13);
    if (derive_status != 0) {
        return Error{ErrorCode::resource_limit, "Password key derivation failed."};
    }

    auto encryption_result = SecureBuffer::allocate(crypto_kdf_KEYBYTES);
    if (!encryption_result) {
        return encryption_result.error();
    }
    SecureBuffer encryption_key = std::move(encryption_result).value();
    std::array<std::uint8_t, 32U> placement_seed{};
    constexpr char kEncryptionContext[crypto_kdf_CONTEXTBYTES] = {'S', 'V', 'L', 'T',
                                                                  'v', '1', 'A', 'E'};
    constexpr char kPlacementContext[crypto_kdf_CONTEXTBYTES] = {'S', 'V', 'L', 'T',
                                                                 'v', '1', 'P', 'L'};
    if (crypto_kdf_derive_from_key(encryption_key.bytes().data(), crypto_kdf_KEYBYTES, 1U,
                                   kEncryptionContext, master.bytes().data()) != 0 ||
        crypto_kdf_derive_from_key(placement_seed.data(), placement_seed.size(), 2U,
                                   kPlacementContext, master.bytes().data()) != 0) {
        sodium_memzero(placement_seed.data(), placement_seed.size());
        return Error{ErrorCode::cryptographic_failure, "Unable to derive payload subkeys."};
    }
    return PayloadKeys{std::move(encryption_key), placement_seed};
}

Result<std::vector<std::uint8_t>> encrypt_authenticated(
    std::span<const std::uint8_t> plaintext, std::span<const std::uint8_t> associated_data,
    std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 24U> nonce) {
    if (plaintext.size() > std::numeric_limits<unsigned long long>::max() -
                               crypto_aead_xchacha20poly1305_ietf_ABYTES ||
        associated_data.size() > std::numeric_limits<unsigned long long>::max()) {
        return Error{ErrorCode::resource_limit,
                     "Payload is too large for authenticated encryption."};
    }
    auto initialized = initialize_sodium();
    if (!initialized) {
        return initialized.error();
    }
    try {
        std::vector<std::uint8_t> output(plaintext.size() +
                                         crypto_aead_xchacha20poly1305_ietf_ABYTES);
        unsigned long long output_size = 0U;
        const int status = crypto_aead_xchacha20poly1305_ietf_encrypt(
            output.data(), &output_size, plaintext.data(),
            static_cast<unsigned long long>(plaintext.size()), associated_data.data(),
            static_cast<unsigned long long>(associated_data.size()), nullptr, nonce.data(),
            key.data());
        if (status != 0) {
            return Error{ErrorCode::cryptographic_failure, "Unable to encrypt payload."};
        }
        output.resize(static_cast<std::size_t>(output_size));
        return output;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate encrypted payload."};
    }
}

Result<std::vector<std::uint8_t>> decrypt_authenticated(
    std::span<const std::uint8_t> ciphertext, std::span<const std::uint8_t> associated_data,
    std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 24U> nonce) {
    if (ciphertext.size() < crypto_aead_xchacha20poly1305_ietf_ABYTES ||
        associated_data.size() > std::numeric_limits<unsigned long long>::max()) {
        return Error{ErrorCode::authentication_failed, "Unable to authenticate payload."};
    }
    auto initialized = initialize_sodium();
    if (!initialized) {
        return initialized.error();
    }
    try {
        std::vector<std::uint8_t> output(ciphertext.size() -
                                         crypto_aead_xchacha20poly1305_ietf_ABYTES);
        unsigned long long output_size = 0U;
        const int status = crypto_aead_xchacha20poly1305_ietf_decrypt(
            output.data(), &output_size, nullptr, ciphertext.data(),
            static_cast<unsigned long long>(ciphertext.size()), associated_data.data(),
            static_cast<unsigned long long>(associated_data.size()), nonce.data(), key.data());
        if (status != 0) {
            if (!output.empty()) {
                sodium_memzero(output.data(), output.size());
            }
            return Error{ErrorCode::authentication_failed, "Unable to authenticate payload."};
        }
        output.resize(static_cast<std::size_t>(output_size));
        return output;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate decrypted payload."};
    }
}

Result<void> fill_random(std::span<std::uint8_t> output) {
    auto initialized = initialize_sodium();
    if (!initialized) {
        return initialized.error();
    }
    if (!output.empty()) {
        randombytes_buf(output.data(), output.size());
    }
    return {};
}

} // namespace stego
