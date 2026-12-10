#include "stego/png.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <png.h>
#include <string>
#include <vector>

namespace stego {
namespace {

struct PngImageOwner {
    png_image image{};

    PngImageOwner() {
        image.version = PNG_IMAGE_VERSION;
    }

    ~PngImageOwner() {
        png_image_free(&image);
    }
};

[[nodiscard]] std::uint32_t read_be32(std::span<const std::uint8_t> bytes,
                                      std::size_t offset) noexcept {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
           static_cast<std::uint32_t>(bytes[offset + 3U]);
}

[[nodiscard]] Error png_error(const png_image& image, const char* fallback) {
    const std::string message = image.message[0] == '\0' ? fallback : image.message;
    return {ErrorCode::invalid_image, "PNG: " + message};
}

} // namespace

Result<Image> PngImage::decode(std::span<const std::uint8_t> bytes) {
    constexpr std::array<std::uint8_t, 8U> kSignature{0x89U, 0x50U, 0x4EU, 0x47U,
                                                      0x0DU, 0x0AU, 0x1AU, 0x0AU};
    if (bytes.size() < 33U || !std::equal(kSignature.begin(), kSignature.end(), bytes.begin()) ||
        read_be32(bytes, 8U) != 13U || bytes[12U] != static_cast<std::uint8_t>('I') ||
        bytes[13U] != static_cast<std::uint8_t>('H') ||
        bytes[14U] != static_cast<std::uint8_t>('D') ||
        bytes[15U] != static_cast<std::uint8_t>('R')) {
        return Error{ErrorCode::invalid_image, "PNG signature or IHDR is truncated or invalid."};
    }
    const std::uint32_t header_width = read_be32(bytes, 16U);
    const std::uint32_t header_height = read_be32(bytes, 20U);
    if (header_width == 0U || header_height == 0U || header_width > kMaxImageDimension ||
        header_height > kMaxImageDimension) {
        return Error{ErrorCode::resource_limit, "PNG dimensions exceed the supported limit."};
    }
    if (bytes[24U] != 8U || (bytes[25U] != 2U && bytes[25U] != 6U)) {
        return Error{ErrorCode::unsupported_format,
                     "Only 8-bit RGB and RGBA PNG images are supported."};
    }

    PngImageOwner owner;
    png_image& png = owner.image;
    if (png_image_begin_read_from_memory(&png, bytes.data(), bytes.size()) == 0) {
        return png_error(png, "unable to read PNG header.");
    }
    if (png.width != header_width || png.height != header_height) {
        return Error{ErrorCode::invalid_image, "PNG dimensions do not match the IHDR."};
    }
    const std::uint32_t width = png.width;
    const std::uint32_t height = png.height;

    png.format = PNG_FORMAT_RGBA;
    const png_alloc_size_t rgba_size = PNG_IMAGE_SIZE(png);
    if (rgba_size == 0U || rgba_size > std::numeric_limits<std::size_t>::max() ||
        rgba_size > kMaxImageChannelBytes) {
        return Error{ErrorCode::resource_limit, "PNG decoded size is invalid."};
    }

    try {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(rgba_size));
        if (png_image_finish_read(&png, nullptr, rgba.data(), 0, nullptr) == 0) {
            return png_error(png, "unable to decode PNG pixels.");
        }

        const std::size_t pixel_count =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        std::vector<std::uint8_t> rgb(pixel_count * 3U);
        std::vector<std::uint8_t> alpha(pixel_count);
        for (std::size_t pixel = 0U; pixel < pixel_count; ++pixel) {
            rgb[pixel * 3U] = rgba[pixel * 4U];
            rgb[pixel * 3U + 1U] = rgba[pixel * 4U + 1U];
            rgb[pixel * 3U + 2U] = rgba[pixel * 4U + 2U];
            alpha[pixel] = rgba[pixel * 4U + 3U];
        }
        return Image{width, height, std::move(rgb), std::move(alpha)};
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate PNG image memory."};
    }
}

Result<std::vector<std::uint8_t>> PngImage::encode(const Image& image) {
    if (image.width() == 0U || image.height() == 0U || image.width() > kMaxImageDimension ||
        image.height() > kMaxImageDimension ||
        image.channels().size() != image.pixel_count() * 3U ||
        image.channels().size() > kMaxImageChannelBytes ||
        (!image.alpha().empty() && image.alpha().size() != image.pixel_count())) {
        return Error{ErrorCode::invalid_image, "PNG image dimensions or channels are invalid."};
    }

    const bool with_alpha = image.has_alpha();
    const std::size_t bytes_per_pixel = with_alpha ? 4U : 3U;
    if (image.pixel_count() > kMaxImageChannelBytes / bytes_per_pixel) {
        return Error{ErrorCode::resource_limit, "PNG image exceeds the memory limit."};
    }
    try {
        std::vector<std::uint8_t> pixels(image.pixel_count() * bytes_per_pixel);
        const auto rgb = image.channels();
        const auto alpha = image.alpha();
        for (std::size_t pixel = 0U; pixel < image.pixel_count(); ++pixel) {
            const std::size_t destination = pixel * bytes_per_pixel;
            pixels[destination] = rgb[pixel * 3U];
            pixels[destination + 1U] = rgb[pixel * 3U + 1U];
            pixels[destination + 2U] = rgb[pixel * 3U + 2U];
            if (with_alpha) {
                pixels[destination + 3U] = alpha[pixel];
            }
        }

        PngImageOwner owner;
        png_image& png = owner.image;
        png.width = image.width();
        png.height = image.height();
        png.format = with_alpha ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;

        png_alloc_size_t output_size = 0U;
        if (png_image_write_to_memory(&png, nullptr, &output_size, 0, pixels.data(), 0, nullptr) ==
            0) {
            return png_error(png, "unable to size PNG output.");
        }
        if (output_size == 0U || output_size > std::numeric_limits<std::size_t>::max()) {
            return Error{ErrorCode::resource_limit, "PNG output size is invalid."};
        }

        std::vector<std::uint8_t> output(static_cast<std::size_t>(output_size));
        if (png_image_write_to_memory(&png, output.data(), &output_size, 0, pixels.data(), 0,
                                      nullptr) == 0) {
            return png_error(png, "unable to encode PNG output.");
        }
        output.resize(static_cast<std::size_t>(output_size));
        return output;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate PNG output memory."};
    }
}

} // namespace stego
