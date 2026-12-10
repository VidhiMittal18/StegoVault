#pragma once

#include "stego/errors.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace stego {

[[nodiscard]] Result<std::vector<std::uint8_t>> compress_data(std::span<const std::uint8_t> input);

[[nodiscard]] Result<std::vector<std::uint8_t>> decompress_data(std::span<const std::uint8_t> input,
                                                                std::size_t expected_size,
                                                                std::size_t maximum_size);

} // namespace stego
