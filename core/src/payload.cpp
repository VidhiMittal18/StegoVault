#include "stego/payload.hpp"

#include "stego/compress.hpp"
#include "stego/crypto.hpp"
#include "stego/lsb_codec.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <sodium.h>
#include <span>
#include <string>
#include <vector>

namespace stego {
namespace {

constexpr std::uint8_t kCompressedFlag = 0x01U;
constexpr std::uint8_t kEncryptedFlag = 0x02U;
constexpr std::uint32_t kMaximumPayloadBytes = 512U * 1024U * 1024U;
constexpr std::size_t kAeadTagBytes = 16U;

void write_u16_be(std::span<std::uint8_t> bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>(value & 0xFFU);
}

void write_u32_be(std::span<std::uint8_t> bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::uint8_t>(value & 0xFFU);
}

[[nodiscard]] std::uint16_t read_u16_be(std::span<const std::uint8_t> bytes,
                                        std::size_t offset) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8U) |
                                      static_cast<std::uint16_t>(bytes[offset + 1U]));
}

[[nodiscard]] std::uint32_t read_u32_be(std::span<const std::uint8_t> bytes,
                                        std::size_t offset) noexcept {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
           static_cast<std::uint32_t>(bytes[offset + 3U]);
}

[[nodiscard]] Error authentication_error() {
    return {ErrorCode::authentication_failed, "Unable to authenticate payload."};
}

[[nodiscard]] bool valid_bits(std::uint8_t bits) noexcept {
    return bits == 1U || bits == 2U || bits == 4U;
}

[[nodiscard]] Result<std::vector<std::uint8_t>>
make_plaintext(std::string_view filename, std::span<const std::uint8_t> contents) {
    if (filename.empty() || filename.size() > std::numeric_limits<std::uint16_t>::max()) {
        return Error{ErrorCode::invalid_argument,
                     "Filename length must be between 1 and 65535 bytes."};
    }
    if (contents.size() > kMaximumPayloadBytes ||
        filename.size() + contents.size() + 2U > kMaximumPayloadBytes) {
        return Error{ErrorCode::resource_limit, "Payload exceeds the configured size limit."};
    }
    try {
        std::vector<std::uint8_t> plaintext(2U + filename.size() + contents.size());
        std::span<std::uint8_t> bytes{plaintext};
        write_u16_be(bytes, 0U, static_cast<std::uint16_t>(filename.size()));
        std::copy(filename.begin(), filename.end(), plaintext.begin() + 2);
        std::copy(contents.begin(), contents.end(),
                  plaintext.begin() + static_cast<std::ptrdiff_t>(2U + filename.size()));
        return plaintext;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate payload container."};
    }
}

[[nodiscard]] Result<std::vector<std::uint8_t>>
select_compressed(std::span<const std::uint8_t> plaintext, bool allow_compression,
                  bool& compressed) {
    compressed = false;
    if (!allow_compression || plaintext.empty()) {
        try {
            return std::vector<std::uint8_t>(plaintext.begin(), plaintext.end());
        } catch (const std::bad_alloc&) {
            return Error{ErrorCode::resource_limit, "Unable to copy payload."};
        }
    }
    auto encoded = compress_data(plaintext);
    if (!encoded) {
        return encoded.error();
    }
    if (encoded.value().size() >= plaintext.size()) {
        try {
            return std::vector<std::uint8_t>(plaintext.begin(), plaintext.end());
        } catch (const std::bad_alloc&) {
            return Error{ErrorCode::resource_limit, "Unable to copy payload."};
        }
    }
    compressed = true;
    return std::move(encoded).value();
}

[[nodiscard]] Result<std::vector<std::uint8_t>>
extract_body(const Image& image, const PayloadHeader& header,
             std::span<const std::uint8_t> password) {
    const std::size_t available = image_capacity_bytes(image, header.bits_per_channel);
    if (header.body_length > available) {
        return authentication_error();
    }
    auto keys_result = derive_payload_keys(password, header.salt);
    if (!keys_result) {
        if (keys_result.error().code == ErrorCode::resource_limit) {
            return keys_result.error();
        }
        return authentication_error();
    }
    PayloadKeys keys = std::move(keys_result).value();
    auto placement =
        make_placement_plan(image, header.placement, keys.placement_seed, header.bits_per_channel);
    if (!placement) {
        return authentication_error();
    }
    Result<std::vector<std::uint8_t>> ciphertext =
        header.bits_per_channel == 1U
            ? LsbCodec<1>::extract_at(image.channels(), header.body_length,
                                      placement.value().positions)
        : header.bits_per_channel == 2U
            ? LsbCodec<2>::extract_at(image.channels(), header.body_length,
                                      placement.value().positions)
            : LsbCodec<4>::extract_at(image.channels(), header.body_length,
                                      placement.value().positions);
    if (!ciphertext) {
        return authentication_error();
    }
    const auto associated_data = header.serialize();
    const std::span<const std::uint8_t, 32U> encryption_key{keys.encryption_key.bytes().data(),
                                                            32U};
    return decrypt_authenticated(ciphertext.value(), associated_data, encryption_key, header.nonce);
}

} // namespace

std::array<std::uint8_t, 64U> PayloadHeader::serialize() const noexcept {
    std::array<std::uint8_t, 64U> bytes{};
    bytes[0] = static_cast<std::uint8_t>('S');
    bytes[1] = static_cast<std::uint8_t>('V');
    bytes[2] = static_cast<std::uint8_t>('L');
    bytes[3] = static_cast<std::uint8_t>('T');
    bytes[4] = 1U;
    bytes[5] = flags;
    bytes[6] = static_cast<std::uint8_t>(placement);
    bytes[7] = bits_per_channel;
    std::copy(salt.begin(), salt.end(), bytes.begin() + 8);
    std::copy(nonce.begin(), nonce.end(), bytes.begin() + 24);
    write_u32_be(bytes, 48U, body_length);
    write_u32_be(bytes, 52U, original_length);
    return bytes;
}

Result<PayloadHeader> PayloadHeader::parse(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 64U || bytes[0] != static_cast<std::uint8_t>('S') ||
        bytes[1] != static_cast<std::uint8_t>('V') || bytes[2] != static_cast<std::uint8_t>('L') ||
        bytes[3] != static_cast<std::uint8_t>('T')) {
        return Error{ErrorCode::not_a_stego_image, "No StegoVault payload header was found."};
    }
    if (bytes[4] != 1U) {
        return authentication_error();
    }

    PayloadHeader header;
    header.flags = bytes[5];
    header.placement = static_cast<Placement>(bytes[6]);
    header.bits_per_channel = bytes[7];
    std::copy_n(bytes.begin() + 8, header.salt.size(), header.salt.begin());
    std::copy_n(bytes.begin() + 24, header.nonce.size(), header.nonce.begin());
    header.body_length = read_u32_be(bytes, 48U);
    header.original_length = read_u32_be(bytes, 52U);

    const bool reserved_zero = std::all_of(bytes.begin() + 56, bytes.begin() + 64,
                                           [](std::uint8_t byte) { return byte == 0U; });
    const bool valid_placement = header.placement == Placement::sequential ||
                                 header.placement == Placement::randomized ||
                                 header.placement == Placement::adaptive;
    if ((header.flags & 0xFCU) != 0U || (header.flags & kEncryptedFlag) == 0U || !valid_placement ||
        !valid_bits(header.bits_per_channel) || !reserved_zero ||
        header.body_length < kAeadTagBytes || header.body_length > kMaximumPayloadBytes ||
        header.original_length > kMaximumPayloadBytes) {
        return authentication_error();
    }
    return header;
}

std::size_t image_capacity_bytes(const Image& image, std::uint8_t bits_per_channel) noexcept {
    return capacity_bytes(image.channels().size(), bits_per_channel);
}

Result<Image> encode_image(const Image& cover, std::string_view filename,
                           std::span<const std::uint8_t> contents, std::string_view password,
                           const PayloadOptions& options) {
    if (!valid_bits(options.bits_per_channel) || password.empty()) {
        return Error{ErrorCode::invalid_argument,
                     "A non-empty password and a supported channel bit depth are required."};
    }
    if (cover.width() == 0U || cover.height() == 0U ||
        cover.channels().size() != cover.pixel_count() * 3U) {
        return Error{ErrorCode::invalid_image, "Cover image RGB channel data is invalid."};
    }
    if (cover.channels().size() < kHeaderCarrierBytes) {
        return Error{ErrorCode::insufficient_capacity,
                     "Image has " + std::to_string(cover.channels().size()) +
                         " channel bytes; the 64-byte header requires 512."};
    }

    auto plaintext_result = make_plaintext(filename, contents);
    if (!plaintext_result) {
        return plaintext_result.error();
    }
    std::vector<std::uint8_t> plaintext = std::move(plaintext_result).value();
    if (plaintext.size() > std::numeric_limits<std::uint32_t>::max()) {
        return Error{ErrorCode::resource_limit, "Payload exceeds the container format size limit."};
    }
    bool compressed = false;
    auto body_input_result = select_compressed(plaintext, options.compress, compressed);
    sodium_memzero(plaintext.data(), plaintext.size());
    if (!body_input_result) {
        return body_input_result.error();
    }
    std::vector<std::uint8_t> body_input = std::move(body_input_result).value();

    if (body_input.size() > std::numeric_limits<std::uint32_t>::max() - kAeadTagBytes) {
        sodium_memzero(body_input.data(), body_input.size());
        return Error{ErrorCode::resource_limit,
                     "Encrypted payload exceeds the container size limit."};
    }

    PayloadHeader header;
    header.flags = static_cast<std::uint8_t>(kEncryptedFlag | (compressed ? kCompressedFlag : 0U));
    header.placement = options.placement;
    header.bits_per_channel = options.bits_per_channel;
    header.body_length = static_cast<std::uint32_t>(body_input.size() + kAeadTagBytes);
    // original_length is the raw [filename length][filename][file bytes] buffer.
    header.original_length = static_cast<std::uint32_t>(2U + filename.size() + contents.size());
    auto random = fill_random(header.salt);
    if (!random) {
        sodium_memzero(body_input.data(), body_input.size());
        return random.error();
    }
    random = fill_random(header.nonce);
    if (!random) {
        sodium_memzero(body_input.data(), body_input.size());
        return random.error();
    }
    if (header.body_length > image_capacity_bytes(cover, options.bits_per_channel)) {
        sodium_memzero(body_input.data(), body_input.size());
        return Error{ErrorCode::insufficient_capacity,
                     "Encrypted payload requires " + std::to_string(header.body_length) +
                         " bytes; image body capacity is " +
                         std::to_string(image_capacity_bytes(cover, options.bits_per_channel)) +
                         " bytes."};
    }

    const auto password_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(password.data()), password.size()};
    auto keys_result = derive_payload_keys(password_bytes, header.salt);
    if (!keys_result) {
        sodium_memzero(body_input.data(), body_input.size());
        return keys_result.error();
    }
    PayloadKeys keys = std::move(keys_result).value();
    const auto associated_data = header.serialize();
    const std::span<const std::uint8_t, 32U> encryption_key{keys.encryption_key.bytes().data(),
                                                            32U};
    auto ciphertext_result =
        encrypt_authenticated(body_input, associated_data, encryption_key, header.nonce);
    sodium_memzero(body_input.data(), body_input.size());
    if (!ciphertext_result) {
        return ciphertext_result.error();
    }
    std::vector<std::uint8_t> ciphertext = std::move(ciphertext_result).value();

    auto placement_result = make_placement_plan(cover, options.placement, keys.placement_seed,
                                                options.bits_per_channel);
    if (!placement_result) {
        sodium_memzero(ciphertext.data(), ciphertext.size());
        return placement_result.error();
    }
    try {
        Image output = cover;
        const auto header_bytes = header.serialize();
        auto header_result =
            LsbCodec<1>::embed(output.channels().first(kHeaderCarrierBytes), header_bytes);
        if (!header_result) {
            sodium_memzero(ciphertext.data(), ciphertext.size());
            return header_result.error();
        }

        Result<void> body_result = options.bits_per_channel == 1U
                                       ? LsbCodec<1>::embed_at(output.channels(), ciphertext,
                                                               placement_result.value().positions)
                                   : options.bits_per_channel == 2U
                                       ? LsbCodec<2>::embed_at(output.channels(), ciphertext,
                                                               placement_result.value().positions)
                                       : LsbCodec<4>::embed_at(output.channels(), ciphertext,
                                                               placement_result.value().positions);
        sodium_memzero(ciphertext.data(), ciphertext.size());
        if (!body_result) {
            return body_result.error();
        }
        return output;
    } catch (const std::bad_alloc&) {
        sodium_memzero(ciphertext.data(), ciphertext.size());
        return Error{ErrorCode::resource_limit, "Unable to allocate stego image."};
    }
}

Result<ExtractedPayload> decode_image(const Image& stego_image, std::string_view password) {
    if (password.empty()) {
        return Error{ErrorCode::invalid_argument, "Password must not be empty."};
    }
    if (stego_image.channels().size() < kHeaderCarrierBytes) {
        return Error{ErrorCode::not_a_stego_image,
                     "Image is too small to contain a payload header."};
    }
    auto header_bytes =
        LsbCodec<1>::extract(stego_image.channels().first(kHeaderCarrierBytes), 64U);
    if (!header_bytes) {
        return Error{ErrorCode::not_a_stego_image, "No StegoVault payload header was found."};
    }
    auto header_result = PayloadHeader::parse(header_bytes.value());
    if (!header_result) {
        return header_result.error();
    }
    const PayloadHeader header = header_result.value();
    const auto password_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(password.data()), password.size()};
    auto plaintext_result = extract_body(stego_image, header, password_bytes);
    if (!plaintext_result) {
        return plaintext_result.error();
    }
    std::vector<std::uint8_t> plaintext = std::move(plaintext_result).value();

    if ((header.flags & kCompressedFlag) != 0U) {
        auto decompressed =
            decompress_data(plaintext, header.original_length, kMaximumPayloadBytes);
        sodium_memzero(plaintext.data(), plaintext.size());
        if (!decompressed) {
            return authentication_error();
        }
        plaintext = std::move(decompressed).value();
    } else if (plaintext.size() != header.original_length) {
        sodium_memzero(plaintext.data(), plaintext.size());
        return authentication_error();
    }

    if (plaintext.size() < 3U) {
        sodium_memzero(plaintext.data(), plaintext.size());
        return authentication_error();
    }
    const std::uint16_t filename_length = read_u16_be(plaintext, 0U);
    if (filename_length == 0U ||
        static_cast<std::size_t>(filename_length) > plaintext.size() - 2U) {
        sodium_memzero(plaintext.data(), plaintext.size());
        return authentication_error();
    }
    const auto filename_begin = plaintext.begin() + 2;
    const auto filename_end = filename_begin + filename_length;
    if (std::find(filename_begin, filename_end, 0U) != filename_end) {
        sodium_memzero(plaintext.data(), plaintext.size());
        return authentication_error();
    }

    try {
        ExtractedPayload output;
        output.filename.assign(filename_begin, filename_end);
        output.contents.assign(filename_end, plaintext.end());
        sodium_memzero(plaintext.data(), plaintext.size());
        return output;
    } catch (const std::bad_alloc&) {
        sodium_memzero(plaintext.data(), plaintext.size());
        return Error{ErrorCode::resource_limit, "Unable to allocate extracted file contents."};
    }
}

} // namespace stego
