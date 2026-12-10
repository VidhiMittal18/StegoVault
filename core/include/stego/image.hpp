#pragma once

#include "stego/errors.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace stego {

inline constexpr std::uint32_t kMaxImageDimension = 16384U;
inline constexpr std::size_t kMaxImageChannelBytes = 512U * 1024U * 1024U;

enum class ImageFormat { bmp, png };

class Image {
  public:
    Image() = default;
    Image(std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> rgb,
          std::vector<std::uint8_t> alpha = {});

    [[nodiscard]] static Result<Image> create(std::uint32_t width, std::uint32_t height);

    [[nodiscard]] std::uint32_t width() const noexcept {
        return width_;
    }
    [[nodiscard]] std::uint32_t height() const noexcept {
        return height_;
    }
    [[nodiscard]] std::span<std::uint8_t> channels() noexcept {
        return rgb_;
    }
    [[nodiscard]] std::span<const std::uint8_t> channels() const noexcept {
        return rgb_;
    }
    [[nodiscard]] std::span<std::uint8_t> alpha() noexcept {
        return alpha_;
    }
    [[nodiscard]] std::span<const std::uint8_t> alpha() const noexcept {
        return alpha_;
    }
    [[nodiscard]] bool has_alpha() const noexcept {
        return !alpha_.empty();
    }
    [[nodiscard]] std::size_t pixel_count() const noexcept;

    [[nodiscard]] Result<std::vector<std::uint8_t>> encode_to_bytes(ImageFormat format) const;
    [[nodiscard]] Result<void> save(const std::filesystem::path& path, ImageFormat format) const;

  private:
    std::uint32_t width_{0};
    std::uint32_t height_{0};
    std::vector<std::uint8_t> rgb_;
    std::vector<std::uint8_t> alpha_;
};

[[nodiscard]] Result<Image> load_image(const std::filesystem::path& path);

} // namespace stego
