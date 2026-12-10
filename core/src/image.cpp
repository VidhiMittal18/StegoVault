#include "stego/image.hpp"

#include "stego/bmp.hpp"
#include "stego/png.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <new>
#include <string>

namespace stego {

Image::Image(std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> rgb,
             std::vector<std::uint8_t> alpha)
    : width_(width), height_(height), rgb_(std::move(rgb)), alpha_(std::move(alpha)) {}

Result<Image> Image::create(std::uint32_t width, std::uint32_t height) {
    if (width == 0U || height == 0U || width > kMaxImageDimension || height > kMaxImageDimension) {
        return Error{ErrorCode::invalid_argument,
                     "Image dimensions are outside the supported range."};
    }
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (count > std::numeric_limits<std::size_t>::max() / 3U ||
        count * 3U > kMaxImageChannelBytes) {
        return Error{ErrorCode::resource_limit, "Image dimensions exceed the memory limit."};
    }
    try {
        return Image{width, height, std::vector<std::uint8_t>(count * 3U, 0U)};
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate image pixels."};
    }
}

std::size_t Image::pixel_count() const noexcept {
    return static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
}

Result<std::vector<std::uint8_t>> Image::encode_to_bytes(ImageFormat format) const {
    switch (format) {
    case ImageFormat::bmp:
        return BmpImage::encode(*this);
    case ImageFormat::png:
        return PngImage::encode(*this);
    }
    return Error{ErrorCode::unsupported_format, "Unsupported image format."};
}

Result<void> Image::save(const std::filesystem::path& path, ImageFormat format) const {
    auto encoded = encode_to_bytes(format);
    if (!encoded) {
        return encoded.error();
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return Error{ErrorCode::io_error, "Unable to open image output path."};
    }
    const auto& bytes = encoded.value();
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!output) {
        return Error{ErrorCode::io_error, "Unable to write image output."};
    }
    return {};
}

Result<Image> load_image(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return Error{ErrorCode::io_error, "Unable to open image input path."};
    }
    const std::streampos end = input.tellg();
    if (end <= 0) {
        return Error{ErrorCode::invalid_image, "Image input is empty."};
    }
    constexpr std::streamoff kMaximumInputBytes = 512LL * 1024LL * 1024LL;
    if (end > kMaximumInputBytes) {
        return Error{ErrorCode::resource_limit, "Image input exceeds the supported size limit."};
    }
    const auto length = static_cast<std::size_t>(end);
    try {
        std::vector<std::uint8_t> bytes(length);
        input.seekg(0, std::ios::beg);
        input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length));
        if (!input) {
            return Error{ErrorCode::io_error, "Unable to read complete image input."};
        }
        if (bytes.size() >= 2U && bytes[0] == static_cast<std::uint8_t>('B') &&
            bytes[1] == static_cast<std::uint8_t>('M')) {
            return BmpImage::decode(bytes);
        }
        constexpr std::array<std::uint8_t, 8U> kPngSignature{0x89U, 0x50U, 0x4EU, 0x47U,
                                                             0x0DU, 0x0AU, 0x1AU, 0x0AU};
        if (bytes.size() >= kPngSignature.size() &&
            std::equal(kPngSignature.begin(), kPngSignature.end(), bytes.begin())) {
            return PngImage::decode(bytes);
        }
        return Error{ErrorCode::unsupported_format, "Only BMP and PNG images are supported."};
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate image input memory."};
    }
}

} // namespace stego
