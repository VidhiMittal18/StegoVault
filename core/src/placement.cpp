#include "stego/placement.hpp"

#include "stego/lsb_codec.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <sodium.h>
#include <vector>

namespace stego {
namespace {

class ChaChaRandom {
  public:
    explicit ChaChaRandom(std::span<const std::uint8_t, 32U> key) {
        std::copy(key.begin(), key.end(), key_.begin());
        nonce_.fill(0U);
    }

    [[nodiscard]] bool next_u64(std::uint64_t& value) noexcept {
        if (offset_ + sizeof(value) > block_.size() && !refill()) {
            return false;
        }
        value = 0U;
        for (std::size_t i = 0U; i < sizeof(value); ++i) {
            value |= static_cast<std::uint64_t>(block_[offset_ + i]) << (8U * i);
        }
        offset_ += sizeof(value);
        return true;
    }

    [[nodiscard]] bool uniform(std::uint64_t bound, std::uint64_t& value) noexcept {
        if (bound == 0U) {
            return false;
        }
        const std::uint64_t threshold = (0U - bound) % bound;
        do {
            if (!next_u64(value)) {
                return false;
            }
        } while (value < threshold);
        value %= bound;
        return true;
    }

  private:
    [[nodiscard]] bool refill() noexcept {
        if (counter_ > std::numeric_limits<std::uint32_t>::max()) {
            return false;
        }
        std::array<std::uint8_t, 64U> zeros{};
        if (crypto_stream_chacha20_ietf_xor_ic(block_.data(), zeros.data(), block_.size(),
                                               nonce_.data(), static_cast<std::uint32_t>(counter_),
                                               key_.data()) != 0) {
            return false;
        }
        ++counter_;
        offset_ = 0U;
        return true;
    }

    std::array<std::uint8_t, 32U> key_{};
    std::array<std::uint8_t, 12U> nonce_{};
    std::array<std::uint8_t, 64U> block_{};
    std::uint64_t counter_{0U};
    std::size_t offset_{block_.size()};
};

struct PositionCost {
    std::size_t index;
    std::uint32_t cost;
    std::uint64_t tie_break;
};

} // namespace

Result<PlacementPlan> make_placement_plan(const Image& image, Placement placement,
                                          std::span<const std::uint8_t, 32U> seed,
                                          std::uint8_t bits_per_channel) {
    const auto rgb = image.channels();
    if (image.width() == 0U || image.height() == 0U || image.width() > kMaxImageDimension ||
        image.height() > kMaxImageDimension || rgb.size() != image.pixel_count() * 3U) {
        return Error{ErrorCode::invalid_image, "Image dimensions or RGB channel data are invalid."};
    }
    if (rgb.size() < kHeaderCarrierBytes) {
        return Error{ErrorCode::insufficient_capacity,
                     "Image has " + std::to_string(rgb.size()) +
                         " channel bytes; the 64-byte header requires 512."};
    }
    if (placement != Placement::sequential && placement != Placement::randomized &&
        placement != Placement::adaptive) {
        return Error{ErrorCode::invalid_argument, "Unknown payload placement mode."};
    }
    if (bits_per_channel != 1U && bits_per_channel != 2U && bits_per_channel != 4U) {
        return Error{ErrorCode::invalid_argument, "Unsupported bits-per-channel value."};
    }
    if (sodium_init() < 0) {
        return Error{ErrorCode::cryptographic_failure, "Unable to initialize the crypto provider."};
    }

    try {
        PlacementPlan plan;
        const std::size_t count = rgb.size() - kHeaderCarrierBytes;
        plan.positions.reserve(count);
        for (std::size_t i = 0U; i < count; ++i) {
            plan.positions.push_back(kHeaderCarrierBytes + i);
        }
        if (placement == Placement::sequential) {
            return plan;
        }

        ChaChaRandom random{seed};
        if (placement == Placement::randomized) {
            for (std::size_t i = plan.positions.size(); i > 1U; --i) {
                std::uint64_t selected = 0U;
                if (!random.uniform(static_cast<std::uint64_t>(i), selected)) {
                    return Error{ErrorCode::cryptographic_failure,
                                 "Unable to generate deterministic placement order."};
                }
                std::swap(plan.positions[i - 1U],
                          plan.positions[static_cast<std::size_t>(selected)]);
            }
            return plan;
        }

        const std::size_t width = static_cast<std::size_t>(image.width());
        const std::size_t height = static_cast<std::size_t>(image.height());
        const auto low_bit_mask = static_cast<std::uint8_t>((1U << bits_per_channel) - 1U);
        std::vector<PositionCost> costs;
        costs.reserve(count);
        for (const std::size_t index : plan.positions) {
            const std::size_t pixel = index / 3U;
            const std::size_t channel = index % 3U;
            const std::size_t x = pixel % width;
            const std::size_t y = pixel / width;
            const std::uint32_t center =
                static_cast<std::uint32_t>(rgb[index] & static_cast<std::uint8_t>(~low_bit_mask));
            std::uint32_t cost = 0U;
            const std::size_t first_y = y == 0U ? 0U : y - 1U;
            const std::size_t last_y = std::min(y + 1U, height - 1U);
            const std::size_t first_x = x == 0U ? 0U : x - 1U;
            const std::size_t last_x = std::min(x + 1U, width - 1U);
            for (std::size_t neighbor_y = first_y; neighbor_y <= last_y; ++neighbor_y) {
                for (std::size_t neighbor_x = first_x; neighbor_x <= last_x; ++neighbor_x) {
                    if (neighbor_x == x && neighbor_y == y) {
                        continue;
                    }
                    const std::size_t neighbor = (neighbor_y * width + neighbor_x) * 3U + channel;
                    const std::uint32_t value = static_cast<std::uint32_t>(
                        rgb[neighbor] & static_cast<std::uint8_t>(~low_bit_mask));
                    cost += center > value ? center - value : value - center;
                }
            }
            std::uint64_t tie = 0U;
            if (!random.next_u64(tie)) {
                return Error{ErrorCode::cryptographic_failure,
                             "Unable to generate adaptive placement tie-break."};
            }
            costs.push_back({index, cost, tie});
        }
        std::sort(costs.begin(), costs.end(),
                  [](const PositionCost& left, const PositionCost& right) {
                      if (left.cost != right.cost) {
                          return left.cost > right.cost;
                      }
                      if (left.tie_break != right.tie_break) {
                          return left.tie_break < right.tie_break;
                      }
                      return left.index < right.index;
                  });
        for (std::size_t i = 0U; i < costs.size(); ++i) {
            plan.positions[i] = costs[i].index;
        }
        return plan;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate image placement map."};
    }
}

} // namespace stego
