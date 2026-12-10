#pragma once

#include "stego/errors.hpp"
#include "stego/image.hpp"
#include "stego/placement.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace stego {

struct PayloadHeader {
    std::uint8_t flags{0U};
    Placement placement{Placement::sequential};
    std::uint8_t bits_per_channel{1U};
    std::array<std::uint8_t, 16U> salt{};
    std::array<std::uint8_t, 24U> nonce{};
    std::uint32_t body_length{0U};
    std::uint32_t original_length{0U};

    [[nodiscard]] std::array<std::uint8_t, 64U> serialize() const noexcept;
    [[nodiscard]] static Result<PayloadHeader> parse(std::span<const std::uint8_t> header_bytes);
};

struct PayloadOptions {
    Placement placement{Placement::sequential};
    std::uint8_t bits_per_channel{1U};
    bool compress{true};
};

struct ExtractedPayload {
    std::string filename;
    std::vector<std::uint8_t> contents;
};

[[nodiscard]] Result<Image> encode_image(const Image& cover, std::string_view filename,
                                         std::span<const std::uint8_t> contents,
                                         std::string_view password,
                                         const PayloadOptions& options = {});

[[nodiscard]] Result<ExtractedPayload> decode_image(const Image& stego_image,
                                                    std::string_view password);

[[nodiscard]] std::size_t image_capacity_bytes(const Image& image,
                                               std::uint8_t bits_per_channel) noexcept;

} // namespace stego
