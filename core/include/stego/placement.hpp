#pragma once

#include "stego/errors.hpp"
#include "stego/image.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace stego {

enum class Placement : std::uint8_t { sequential = 0U, randomized = 1U, adaptive = 2U };

struct PlacementPlan {
    std::vector<std::size_t> positions;
};

[[nodiscard]] Result<PlacementPlan> make_placement_plan(const Image& image, Placement placement,
                                                        std::span<const std::uint8_t, 32U> seed,
                                                        std::uint8_t bits_per_channel = 1U);

} // namespace stego
