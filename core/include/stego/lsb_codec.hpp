#pragma once

#include "stego/errors.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <span>
#include <vector>

namespace stego {

inline constexpr std::size_t kPayloadHeaderBytes = 64U;
inline constexpr std::size_t kHeaderCarrierBytes = kPayloadHeaderBytes * 8U;

[[nodiscard]] constexpr std::size_t capacity_bytes(std::size_t channel_count,
                                                   std::uint8_t bits_per_channel) noexcept {
    if (bits_per_channel != 1U && bits_per_channel != 2U && bits_per_channel != 4U) {
        return 0U;
    }
    if (channel_count <= kHeaderCarrierBytes) {
        return 0U;
    }
    const std::size_t body_channels = channel_count - kHeaderCarrierBytes;
    return (body_channels / 8U) * bits_per_channel + ((body_channels % 8U) * bits_per_channel) / 8U;
}

template <int BitsPerChannel> class LsbCodec {
    static_assert(BitsPerChannel == 1 || BitsPerChannel == 2 || BitsPerChannel == 4,
                  "BitsPerChannel must be 1, 2, or 4.");

  public:
    static constexpr std::uint8_t bits_per_channel = static_cast<std::uint8_t>(BitsPerChannel);
    static constexpr std::uint8_t mask = static_cast<std::uint8_t>((1U << BitsPerChannel) - 1U);

    [[nodiscard]] static Result<void> embed(std::span<std::uint8_t> carriers,
                                            std::span<const std::uint8_t> data) {
        return embed_impl(carriers, data, {});
    }

    [[nodiscard]] static Result<void> embed_at(std::span<std::uint8_t> carriers,
                                               std::span<const std::uint8_t> data,
                                               std::span<const std::size_t> positions) {
        return embed_impl(carriers, data, positions);
    }

    [[nodiscard]] static Result<std::vector<std::uint8_t>>
    extract(std::span<const std::uint8_t> carriers, std::size_t byte_count) {
        return extract_impl(carriers, byte_count, {});
    }

    [[nodiscard]] static Result<std::vector<std::uint8_t>>
    extract_at(std::span<const std::uint8_t> carriers, std::size_t byte_count,
               std::span<const std::size_t> positions) {
        return extract_impl(carriers, byte_count, positions);
    }

  private:
    [[nodiscard]] static std::size_t capacity(std::size_t carrier_count) noexcept {
        const std::size_t bits = carrier_count / 8U * static_cast<std::size_t>(BitsPerChannel);
        const std::size_t remainder = carrier_count % 8U * static_cast<std::size_t>(BitsPerChannel);
        return bits + remainder / 8U;
    }

    [[nodiscard]] static Result<void> embed_impl(std::span<std::uint8_t> carriers,
                                                 std::span<const std::uint8_t> data,
                                                 std::span<const std::size_t> positions) {
        const std::size_t available = positions.empty() ? carriers.size() : positions.size();
        if (data.size() > capacity(available)) {
            return Error{ErrorCode::insufficient_capacity,
                         "Payload requires " + std::to_string(data.size()) +
                             " bytes; carrier capacity is " + std::to_string(capacity(available)) +
                             " bytes."};
        }
        if (data.size() > std::numeric_limits<std::size_t>::max() / 8U) {
            return Error{ErrorCode::resource_limit,
                         "Payload bit count overflows addressable memory."};
        }
        const std::size_t bit_count = data.size() * 8U;
        const std::size_t used_carriers = bit_count / static_cast<std::size_t>(BitsPerChannel);
        for (std::size_t carrier = 0U; carrier < used_carriers; ++carrier) {
            const std::size_t source_bit = carrier * static_cast<std::size_t>(BitsPerChannel);
            const std::size_t source_byte = source_bit / 8U;
            const std::size_t shift =
                8U - static_cast<std::size_t>(BitsPerChannel) - source_bit % 8U;
            const std::uint8_t symbol =
                static_cast<std::uint8_t>((data[source_byte] >> shift) & mask);
            const std::size_t position = positions.empty() ? carrier : positions[carrier];
            if (position >= carriers.size()) {
                return Error{ErrorCode::invalid_argument, "Carrier position is out of range."};
            }
            carriers[position] = static_cast<std::uint8_t>(
                (carriers[position] & static_cast<std::uint8_t>(~mask)) | symbol);
        }
        return {};
    }

    [[nodiscard]] static Result<std::vector<std::uint8_t>>
    extract_impl(std::span<const std::uint8_t> carriers, std::size_t byte_count,
                 std::span<const std::size_t> positions) {
        const std::size_t available = positions.empty() ? carriers.size() : positions.size();
        if (byte_count > capacity(available)) {
            return Error{ErrorCode::insufficient_capacity,
                         "Requested " + std::to_string(byte_count) +
                             " bytes; carrier capacity is " + std::to_string(capacity(available)) +
                             " bytes."};
        }
        if (byte_count > std::numeric_limits<std::size_t>::max() / 8U) {
            return Error{ErrorCode::resource_limit,
                         "Requested payload size overflows addressable memory."};
        }
        try {
            std::vector<std::uint8_t> output(byte_count, 0U);
            const std::size_t used_carriers =
                byte_count * 8U / static_cast<std::size_t>(BitsPerChannel);
            for (std::size_t carrier = 0U; carrier < used_carriers; ++carrier) {
                const std::size_t destination_bit =
                    carrier * static_cast<std::size_t>(BitsPerChannel);
                const std::size_t destination_byte = destination_bit / 8U;
                const std::size_t shift =
                    8U - static_cast<std::size_t>(BitsPerChannel) - destination_bit % 8U;
                const std::size_t position = positions.empty() ? carrier : positions[carrier];
                if (position >= carriers.size()) {
                    return Error{ErrorCode::invalid_argument, "Carrier position is out of range."};
                }
                const std::uint8_t symbol = static_cast<std::uint8_t>(carriers[position] & mask);
                output[destination_byte] |= static_cast<std::uint8_t>(symbol << shift);
            }
            return output;
        } catch (const std::bad_alloc&) {
            return Error{ErrorCode::resource_limit, "Unable to allocate extracted payload."};
        }
    }
};

} // namespace stego
