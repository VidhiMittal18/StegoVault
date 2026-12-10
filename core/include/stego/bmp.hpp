#pragma once

#include "stego/errors.hpp"
#include "stego/image.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace stego {

class BmpImage {
  public:
    [[nodiscard]] static Result<Image> decode(std::span<const std::uint8_t> bytes);
    [[nodiscard]] static Result<std::vector<std::uint8_t>> encode(const Image& image);
};

} // namespace stego
