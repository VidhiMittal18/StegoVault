#include "stego/bmp.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <vector>

namespace stego {
namespace {

[[nodiscard]] std::uint16_t read_u16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
}

[[nodiscard]] std::uint32_t read_u32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

void write_u16(std::span<std::uint8_t> bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void write_u32(std::span<std::uint8_t> bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

[[nodiscard]] Error invalid_bmp(std::string message) {
    return {ErrorCode::invalid_image, std::move(message)};
}

} // namespace

Result<Image> BmpImage::decode(std::span<const std::uint8_t> bytes) {
    constexpr std::size_t kMinimumHeaderSize = 54U;
    if (bytes.size() < kMinimumHeaderSize) {
        return invalid_bmp("BMP header is truncated.");
    }
    if (bytes[0] != static_cast<std::uint8_t>('B') || bytes[1] != static_cast<std::uint8_t>('M')) {
        return Error{ErrorCode::unsupported_format, "Input is not a BMP image."};
    }

    const std::uint32_t declared_file_size = read_u32(bytes, 2U);
    const std::uint32_t pixel_offset = read_u32(bytes, 10U);
    const std::uint32_t dib_size = read_u32(bytes, 14U);
    if (dib_size < 40U || static_cast<std::size_t>(dib_size) > bytes.size() - 14U) {
        return invalid_bmp("Unsupported or truncated BMP DIB header.");
    }
    if (static_cast<std::size_t>(pixel_offset) < 14U + static_cast<std::size_t>(dib_size) ||
        pixel_offset > bytes.size()) {
        return invalid_bmp("BMP pixel offset is outside the input.");
    }
    if (read_u16(bytes, 26U) != 1U || read_u16(bytes, 28U) != 24U || read_u32(bytes, 30U) != 0U) {
        return Error{ErrorCode::unsupported_format,
                     "Only uncompressed 24-bit BMP images are supported."};
    }

    const std::int32_t signed_width = std::bit_cast<std::int32_t>(read_u32(bytes, 18U));
    const std::int32_t signed_height = std::bit_cast<std::int32_t>(read_u32(bytes, 22U));
    if (signed_width <= 0 || signed_height == 0 ||
        signed_height == std::numeric_limits<std::int32_t>::min()) {
        return invalid_bmp("BMP dimensions are invalid.");
    }

    const auto width = static_cast<std::uint32_t>(signed_width);
    const auto height =
        static_cast<std::uint32_t>(signed_height < 0 ? -signed_height : signed_height);
    if (width > kMaxImageDimension || height > kMaxImageDimension) {
        return Error{ErrorCode::resource_limit, "BMP dimensions exceed the supported limit."};
    }
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3U;
    const std::size_t row_stride = (row_bytes + 3U) & ~std::size_t{3U};
    const std::size_t pixel_bytes = row_stride * static_cast<std::size_t>(height);
    const std::size_t pixel_start = static_cast<std::size_t>(pixel_offset);
    if (pixel_bytes > bytes.size() - pixel_start || pixel_bytes > kMaxImageChannelBytes) {
        return invalid_bmp("BMP pixel data is truncated.");
    }
    if (declared_file_size != 0U &&
        (declared_file_size > bytes.size() ||
         static_cast<std::size_t>(declared_file_size) < pixel_start + pixel_bytes)) {
        return invalid_bmp("BMP file size does not match the available pixel data.");
    }

    auto image_result = Image::create(width, height);
    if (!image_result) {
        return image_result.error();
    }

    Image image = std::move(image_result).value();
    auto destination = image.channels();
    const bool top_down = signed_height < 0;
    for (std::size_t source_y = 0U; source_y < height; ++source_y) {
        const std::size_t destination_y =
            top_down ? source_y : static_cast<std::size_t>(height) - 1U - source_y;
        const std::size_t source_row = pixel_start + source_y * row_stride;
        const std::size_t destination_row = destination_y * row_bytes;
        for (std::size_t x = 0U; x < width; ++x) {
            const std::size_t source = source_row + x * 3U;
            const std::size_t target = destination_row + x * 3U;
            destination[target] = bytes[source + 2U];
            destination[target + 1U] = bytes[source + 1U];
            destination[target + 2U] = bytes[source];
        }
    }
    return image;
}

Result<std::vector<std::uint8_t>> BmpImage::encode(const Image& image) {
    const std::uint32_t width = image.width();
    const std::uint32_t height = image.height();
    if (width == 0U || height == 0U || width > kMaxImageDimension || height > kMaxImageDimension ||
        image.channels().size() != image.pixel_count() * 3U) {
        return invalid_bmp("Image dimensions or RGB channel count are invalid.");
    }

    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3U;
    const std::size_t row_stride = (row_bytes + 3U) & ~std::size_t{3U};
    const std::size_t pixel_bytes = row_stride * static_cast<std::size_t>(height);
    constexpr std::size_t kHeaderSize = 54U;
    if (pixel_bytes > std::numeric_limits<std::uint32_t>::max() - kHeaderSize) {
        return Error{ErrorCode::resource_limit, "BMP output exceeds the format size limit."};
    }

    try {
        std::vector<std::uint8_t> output(kHeaderSize + pixel_bytes, 0U);
        std::span<std::uint8_t> bytes{output};
        bytes[0] = static_cast<std::uint8_t>('B');
        bytes[1] = static_cast<std::uint8_t>('M');
        write_u32(bytes, 2U, static_cast<std::uint32_t>(output.size()));
        write_u32(bytes, 10U, static_cast<std::uint32_t>(kHeaderSize));
        write_u32(bytes, 14U, 40U);
        write_u32(bytes, 18U, width);
        write_u32(bytes, 22U, height);
        write_u16(bytes, 26U, 1U);
        write_u16(bytes, 28U, 24U);
        write_u32(bytes, 34U, static_cast<std::uint32_t>(pixel_bytes));
        write_u32(bytes, 38U, 2835U);
        write_u32(bytes, 42U, 2835U);

        const auto source = image.channels();
        for (std::size_t y = 0U; y < height; ++y) {
            const std::size_t source_y = static_cast<std::size_t>(height) - 1U - y;
            const std::size_t source_row = source_y * row_bytes;
            const std::size_t destination_row = kHeaderSize + y * row_stride;
            for (std::size_t x = 0U; x < width; ++x) {
                const std::size_t from = source_row + x * 3U;
                const std::size_t to = destination_row + x * 3U;
                bytes[to] = source[from + 2U];
                bytes[to + 1U] = source[from + 1U];
                bytes[to + 2U] = source[from];
            }
        }
        return output;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate BMP output."};
    }
}

} // namespace stego
