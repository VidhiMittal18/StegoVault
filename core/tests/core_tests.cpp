#include "stego/bmp.hpp"
#include "stego/compress.hpp"
#include "stego/crypto.hpp"
#include "stego/image.hpp"
#include "stego/lsb_codec.hpp"
#include "stego/metrics.hpp"
#include "stego/payload.hpp"
#include "stego/placement.hpp"
#include "stego/png.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>
#include <random>
#include <sodium.h>
#include <span>
#include <string>
#include <vector>

namespace stego {
namespace {

[[nodiscard]] Image make_cover(std::uint32_t width, std::uint32_t height) {
    auto image = Image::create(width, height);
    EXPECT_TRUE(image.has_value());
    if (!image) {
        return {};
    }
    for (std::size_t i = 0U; i < image.value().channels().size(); ++i) {
        image.value().channels()[i] = static_cast<std::uint8_t>((i * 73U + i / 7U) & 0xFFU);
    }
    return std::move(image).value();
}

template <int Bits> void lsb_roundtrip() {
    std::array<std::uint8_t, 240U> carriers{};
    for (std::size_t i = 0U; i < carriers.size(); ++i) {
        carriers[i] = static_cast<std::uint8_t>((i * 37U + 19U) & 0xFFU);
    }
    const auto original = carriers;
    std::array<std::uint8_t, 20U> payload{};
    for (std::size_t i = 0U; i < payload.size(); ++i) {
        payload[i] = static_cast<std::uint8_t>((i * 11U + 5U) & 0xFFU);
    }
    const auto embedded = LsbCodec<Bits>::embed(carriers, payload);
    ASSERT_TRUE(embedded.has_value());
    const auto extracted = LsbCodec<Bits>::extract(carriers, payload.size());
    ASSERT_TRUE(extracted.has_value());
    EXPECT_EQ(extracted.value(), std::vector<std::uint8_t>(payload.begin(), payload.end()));
    for (std::size_t i = 0U; i < carriers.size(); ++i) {
        EXPECT_EQ(static_cast<std::uint8_t>(carriers[i] &
                                            static_cast<std::uint8_t>(~LsbCodec<Bits>::mask)),
                  static_cast<std::uint8_t>(original[i] &
                                            static_cast<std::uint8_t>(~LsbCodec<Bits>::mask)));
    }
}

template <int Bits>
[[nodiscard]] Result<void> embed_property_payload(Image& image,
                                                  std::span<const std::uint8_t> payload,
                                                  std::span<const std::size_t> positions) {
    return LsbCodec<Bits>::embed_at(image.channels(), payload, positions);
}

template <int Bits>
[[nodiscard]] Result<std::vector<std::uint8_t>>
extract_property_payload(const Image& image, std::size_t payload_size,
                         std::span<const std::size_t> positions) {
    return LsbCodec<Bits>::extract_at(image.channels(), payload_size, positions);
}

[[nodiscard]] Result<void> embed_for_bits(Image& image, std::span<const std::uint8_t> payload,
                                          std::span<const std::size_t> positions,
                                          std::uint8_t bits) {
    if (bits == 1U) {
        return embed_property_payload<1>(image, payload, positions);
    }
    if (bits == 2U) {
        return embed_property_payload<2>(image, payload, positions);
    }
    return embed_property_payload<4>(image, payload, positions);
}

[[nodiscard]] Result<std::vector<std::uint8_t>>
extract_for_bits(const Image& image, std::size_t payload_size,
                 std::span<const std::size_t> positions, std::uint8_t bits) {
    if (bits == 1U) {
        return extract_property_payload<1>(image, payload_size, positions);
    }
    if (bits == 2U) {
        return extract_property_payload<2>(image, payload_size, positions);
    }
    return extract_property_payload<4>(image, payload_size, positions);
}

TEST(BmpImage, RoundTripHandlesPaddingAndBottomUpRows) {
    auto source = make_cover(3U, 2U);
    const auto encoded = BmpImage::encode(source);
    ASSERT_TRUE(encoded.has_value());
    EXPECT_EQ(encoded.value().size(), 54U + 24U);
    const auto decoded = BmpImage::decode(encoded.value());
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded.value().width(), 3U);
    EXPECT_EQ(decoded.value().height(), 2U);
    EXPECT_TRUE(std::equal(decoded.value().channels().begin(), decoded.value().channels().end(),
                           source.channels().begin(), source.channels().end()));
}

TEST(BmpImage, HandlesTopDownNegativeHeight) {
    const auto source = make_cover(3U, 2U);
    auto encoded = BmpImage::encode(source);
    ASSERT_TRUE(encoded.has_value());
    constexpr std::size_t kHeaderSize = 54U;
    constexpr std::size_t kPaddedRowSize = 12U;
    std::swap_ranges(
        encoded.value().begin() + static_cast<std::ptrdiff_t>(kHeaderSize),
        encoded.value().begin() + static_cast<std::ptrdiff_t>(kHeaderSize + kPaddedRowSize),
        encoded.value().begin() + static_cast<std::ptrdiff_t>(kHeaderSize + kPaddedRowSize));
    encoded.value()[22U] = 0xFEU;
    encoded.value()[23U] = 0xFFU;
    encoded.value()[24U] = 0xFFU;
    encoded.value()[25U] = 0xFFU;
    const auto decoded = BmpImage::decode(encoded.value());
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(std::equal(decoded.value().channels().begin(), decoded.value().channels().end(),
                           source.channels().begin(), source.channels().end()));
}

TEST(BmpImage, RejectsTruncatedAndUnsupportedHeaders) {
    const std::array<std::uint8_t, 3U> truncated{'B', 'M', 0U};
    EXPECT_FALSE(BmpImage::decode(truncated).has_value());

    auto encoded = BmpImage::encode(make_cover(2U, 2U));
    ASSERT_TRUE(encoded.has_value());
    encoded.value()[28U] = 32U;
    EXPECT_EQ(BmpImage::decode(encoded.value()).error().code, ErrorCode::unsupported_format);

    encoded = BmpImage::encode(make_cover(2U, 2U));
    ASSERT_TRUE(encoded.has_value());
    encoded.value()[18U] = 0xFFU;
    encoded.value()[19U] = 0xFFU;
    encoded.value()[20U] = 0xFFU;
    encoded.value()[21U] = 0x7FU;
    EXPECT_FALSE(BmpImage::decode(encoded.value()).has_value());
}

TEST(PngImage, RoundTripPreservesAlpha) {
    std::vector<std::uint8_t> rgb{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U};
    std::vector<std::uint8_t> alpha{0U, 127U, 255U};
    const Image source{3U, 1U, rgb, alpha};
    const auto encoded = PngImage::encode(source);
    ASSERT_TRUE(encoded.has_value());
    const auto decoded = PngImage::decode(encoded.value());
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(std::equal(decoded.value().channels().begin(), decoded.value().channels().end(),
                           source.channels().begin(), source.channels().end()));
    EXPECT_TRUE(std::equal(decoded.value().alpha().begin(), decoded.value().alpha().end(),
                           source.alpha().begin(), source.alpha().end()));
}

TEST(PngImage, RejectsTruncatedInput) {
    const std::array<std::uint8_t, 8U> signature{0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU};
    EXPECT_FALSE(PngImage::decode(signature).has_value());
}

TEST(PngImage, RejectsWrongBitDepthAndHugeDimensions) {
    auto encoded = PngImage::encode(make_cover(2U, 2U));
    ASSERT_TRUE(encoded.has_value());
    encoded.value()[24U] = 16U;
    EXPECT_EQ(PngImage::decode(encoded.value()).error().code, ErrorCode::unsupported_format);

    encoded = PngImage::encode(make_cover(2U, 2U));
    ASSERT_TRUE(encoded.has_value());
    encoded.value()[16U] = 0xFFU;
    encoded.value()[17U] = 0xFFU;
    encoded.value()[18U] = 0xFFU;
    encoded.value()[19U] = 0xFFU;
    EXPECT_EQ(PngImage::decode(encoded.value()).error().code, ErrorCode::resource_limit);
}

TEST(LsbCodec, RoundTripsEverySupportedBitDepth) {
    lsb_roundtrip<1>();
    lsb_roundtrip<2>();
    lsb_roundtrip<4>();
}

TEST(LsbCodec, ReportsExactCapacityFailure) {
    std::array<std::uint8_t, 8U> carriers{};
    const std::array<std::uint8_t, 2U> payload{1U, 2U};
    const auto result = LsbCodec<1>::embed(carriers, payload);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::insufficient_capacity);
    EXPECT_NE(result.error().message.find("2 bytes"), std::string::npos);
}

TEST(Placement, RandomizedOrderIsStableAndDistinct) {
    auto image = make_cover(32U, 32U);
    std::array<std::uint8_t, 32U> seed{};
    for (std::size_t i = 0U; i < seed.size(); ++i) {
        seed[i] = static_cast<std::uint8_t>(i * 13U);
    }
    const auto first = make_placement_plan(image, Placement::randomized, seed);
    const auto second = make_placement_plan(image, Placement::randomized, seed);
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(first.value().positions, second.value().positions);
    EXPECT_EQ(first.value().positions.size(), image.channels().size() - kHeaderCarrierBytes);
    auto sorted = first.value().positions;
    std::sort(sorted.begin(), sorted.end());
    EXPECT_EQ(std::adjacent_find(sorted.begin(), sorted.end()), sorted.end());
}

TEST(Placement, AdaptiveMapIgnoresModifiedLowBitsForOneThousandImages) {
    std::mt19937 generator{0x5EEDU};
    std::uniform_int_distribution<unsigned int> channel_value(0U, 255U);
    std::array<std::uint8_t, 32U> seed{};
    for (std::size_t iteration = 0U; iteration < 1000U; ++iteration) {
        Image image = make_cover(24U, 24U);
        for (auto& channel : image.channels()) {
            channel = static_cast<std::uint8_t>(channel_value(generator));
        }
        for (std::size_t i = 0U; i < seed.size(); ++i) {
            seed[i] = static_cast<std::uint8_t>(generator());
        }
        const auto initial_plan = make_placement_plan(image, Placement::adaptive, seed);
        ASSERT_TRUE(initial_plan.has_value());
        std::array<std::uint8_t, 64U> header{};
        for (std::size_t i = 0U; i < header.size(); ++i) {
            header[i] = static_cast<std::uint8_t>(generator());
        }
        ASSERT_TRUE(LsbCodec<1>::embed(image.channels().first(kHeaderCarrierBytes), header));
        const std::array<std::uint8_t, 5U> payload{1U, 4U, 9U, 16U, 25U};
        ASSERT_TRUE(
            LsbCodec<1>::embed_at(image.channels(), payload, initial_plan.value().positions));
        const auto rebuilt_plan = make_placement_plan(image, Placement::adaptive, seed);
        ASSERT_TRUE(rebuilt_plan.has_value());
        EXPECT_EQ(rebuilt_plan.value().positions, initial_plan.value().positions);
        const auto extracted = LsbCodec<1>::extract_at(image.channels(), payload.size(),
                                                       rebuilt_plan.value().positions);
        ASSERT_TRUE(extracted.has_value());
        EXPECT_EQ(extracted.value(), std::vector<std::uint8_t>(payload.begin(), payload.end()));
    }
}

TEST(Property, OneHundredThousandPlacementAndBitDepthRoundTrips) {
    std::mt19937 generator{0x51A7U};
    std::uniform_int_distribution<unsigned int> byte_value(0U, 255U);
    constexpr std::array<Placement, 3U> placements{Placement::sequential, Placement::randomized,
                                                   Placement::adaptive};
    constexpr std::array<std::uint8_t, 3U> bit_depths{1U, 2U, 4U};
    for (std::size_t iteration = 0U; iteration < 100000U; ++iteration) {
        Image image = make_cover(20U, 20U);
        for (auto& channel : image.channels()) {
            channel = static_cast<std::uint8_t>(byte_value(generator));
        }
        std::array<std::uint8_t, 64U> header{};
        for (auto& byte : header) {
            byte = static_cast<std::uint8_t>(byte_value(generator));
        }
        ASSERT_TRUE(LsbCodec<1>::embed(image.channels().first(kHeaderCarrierBytes), header));

        std::array<std::uint8_t, 32U> seed{};
        for (auto& byte : seed) {
            byte = static_cast<std::uint8_t>(byte_value(generator));
        }
        const Placement placement = placements[iteration % placements.size()];
        const std::uint8_t bits = bit_depths[(iteration / placements.size()) % bit_depths.size()];
        const auto plan = make_placement_plan(image, placement, seed, bits);
        ASSERT_TRUE(plan.has_value());
        const std::size_t capacity = capacity_bytes(image.channels().size(), bits);
        const std::size_t payload_size =
            capacity == 0U ? 0U : static_cast<std::size_t>(generator()) % (capacity + 1U);
        std::vector<std::uint8_t> payload(payload_size);
        for (auto& byte : payload) {
            byte = static_cast<std::uint8_t>(byte_value(generator));
        }

        ASSERT_TRUE(embed_for_bits(image, payload, plan.value().positions, bits));
        const auto rebuilt_plan = make_placement_plan(image, placement, seed, bits);
        ASSERT_TRUE(rebuilt_plan.has_value());
        const auto decoded =
            extract_for_bits(image, payload.size(), rebuilt_plan.value().positions, bits);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(decoded.value(), payload);
    }
}

TEST(Payload, EncryptsRoundTripAndUnifiesPasswordAndTamperFailures) {
    Image cover = make_cover(64U, 64U);
    const std::array<std::uint8_t, 13U> contents{'s', 'a', 'f', 'e', ' ', 'p', 'a',
                                                 'y', 'l', 'o', 'a', 'd', '!'};
    const std::string password{"correct horse battery staple"};
    PayloadOptions options;
    options.placement = Placement::adaptive;
    options.bits_per_channel = 2U;

    auto encoded = encode_image(cover, "message.txt", contents, password, options);
    ASSERT_TRUE(encoded.has_value());
    const auto decoded = decode_image(encoded.value(), password);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded.value().filename, "message.txt");
    EXPECT_EQ(decoded.value().contents,
              std::vector<std::uint8_t>(contents.begin(), contents.end()));

    const auto wrong_password = decode_image(encoded.value(), "not the same password");
    ASSERT_FALSE(wrong_password.has_value());
    EXPECT_EQ(wrong_password.error().code, ErrorCode::authentication_failed);

    Image tampered_header = encoded.value();
    const auto header_bytes =
        LsbCodec<1>::extract(tampered_header.channels().first(kHeaderCarrierBytes), 64U);
    ASSERT_TRUE(header_bytes.has_value());
    auto modified_header = header_bytes.value();
    modified_header[24U] ^= 0x01U;
    ASSERT_TRUE(
        LsbCodec<1>::embed(tampered_header.channels().first(kHeaderCarrierBytes), modified_header));
    const auto tampered_header_result = decode_image(tampered_header, password);
    ASSERT_FALSE(tampered_header_result.has_value());
    EXPECT_EQ(tampered_header_result.error().code, ErrorCode::authentication_failed);

    const auto parsed_header = PayloadHeader::parse(header_bytes.value());
    ASSERT_TRUE(parsed_header.has_value());
    const auto password_bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(password.data()), password.size()};
    const auto keys = derive_payload_keys(password_bytes, parsed_header.value().salt);
    ASSERT_TRUE(keys.has_value());
    const auto body_plan =
        make_placement_plan(encoded.value(), parsed_header.value().placement,
                            keys.value().placement_seed, parsed_header.value().bits_per_channel);
    ASSERT_TRUE(body_plan.has_value());
    Image tampered_body = encoded.value();
    tampered_body.channels()[body_plan.value().positions.front()] ^= 0x01U;
    const auto tampered_body_result = decode_image(tampered_body, password);
    ASSERT_FALSE(tampered_body_result.has_value());
    EXPECT_EQ(tampered_body_result.error().code, ErrorCode::authentication_failed);
}

TEST(Payload, RejectsNonStegoImageAndInsufficientCapacity) {
    Image empty_cover = make_cover(8U, 8U);
    const std::array<std::uint8_t, 1U> byte{0x42U};
    const auto too_small = encode_image(empty_cover, "x.bin", byte, "password", PayloadOptions{});
    ASSERT_FALSE(too_small.has_value());
    EXPECT_EQ(too_small.error().code, ErrorCode::insufficient_capacity);

    Image cover = make_cover(32U, 32U);
    const auto not_stego = decode_image(cover, "password");
    ASSERT_FALSE(not_stego.has_value());
    EXPECT_EQ(not_stego.error().code, ErrorCode::not_a_stego_image);
}

TEST(Metrics, IdenticalAndChangedImagesHaveExpectedValues) {
    Image original = make_cover(16U, 16U);
    Image identical = original;
    const auto identical_psnr = psnr(original, identical);
    const auto identical_ssim = ssim(original, identical);
    ASSERT_TRUE(identical_psnr.has_value());
    ASSERT_TRUE(identical_ssim.has_value());
    EXPECT_TRUE(std::isinf(identical_psnr.value()));
    EXPECT_NEAR(identical_ssim.value(), 1.0, 1.0e-12);

    Image changed = original;
    changed.channels()[0] ^= 0x01U;
    const auto changed_psnr = psnr(original, changed);
    const auto changes = diff_map(original, changed);
    ASSERT_TRUE(changed_psnr.has_value());
    ASSERT_TRUE(changes.has_value());
    EXPECT_GT(changed_psnr.value(), 50.0);
    EXPECT_EQ(changes.value()[0], 1U);
    EXPECT_EQ(std::count(changes.value().begin(), changes.value().end(), 1U), 1);
}

TEST(Compression, RoundTripsAndRejectsMismatchedLength) {
    const std::string text{"compressible words compressible words compressible words"};
    const auto input = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    const auto compressed = compress_data(input);
    ASSERT_TRUE(compressed.has_value());
    const auto restored = decompress_data(compressed.value(), input.size(), 1024U);
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(restored.value(), std::vector<std::uint8_t>(input.begin(), input.end()));
    EXPECT_FALSE(decompress_data(compressed.value(), input.size() + 1U, 1024U).has_value());
}

} // namespace
} // namespace stego

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
