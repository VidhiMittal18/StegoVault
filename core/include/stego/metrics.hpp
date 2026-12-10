#pragma once

#include "stego/errors.hpp"
#include "stego/image.hpp"

#include <cstdint>
#include <vector>

namespace stego {

[[nodiscard]] Result<double> psnr(const Image& original, const Image& compared);
[[nodiscard]] Result<double> ssim(const Image& original, const Image& compared);
[[nodiscard]] Result<std::vector<std::uint8_t>> diff_map(const Image& original,
                                                         const Image& compared);

} // namespace stego
