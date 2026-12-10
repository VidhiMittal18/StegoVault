#include "stego/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <vector>

namespace stego {
namespace {

[[nodiscard]] bool same_dimensions(const Image& left, const Image& right) noexcept {
    return left.width() == right.width() && left.height() == right.height() &&
           left.channels().size() == right.channels().size();
}

[[nodiscard]] double gray_at(std::span<const std::uint8_t> rgb, std::size_t pixel) noexcept {
    const std::size_t offset = pixel * 3U;
    return 0.299 * static_cast<double>(rgb[offset]) +
           0.587 * static_cast<double>(rgb[offset + 1U]) +
           0.114 * static_cast<double>(rgb[offset + 2U]);
}

} // namespace

Result<double> psnr(const Image& original, const Image& compared) {
    if (!same_dimensions(original, compared) || original.channels().empty()) {
        return Error{ErrorCode::invalid_argument,
                     "Images must have identical non-empty dimensions."};
    }
    const auto left = original.channels();
    const auto right = compared.channels();
    long double squared_error = 0.0L;
    for (std::size_t i = 0U; i < left.size(); ++i) {
        const long double difference =
            static_cast<long double>(left[i]) - static_cast<long double>(right[i]);
        squared_error += difference * difference;
    }
    const long double mean_squared_error = squared_error / static_cast<long double>(left.size());
    if (mean_squared_error == 0.0L) {
        return std::numeric_limits<double>::infinity();
    }
    const long double peak = 255.0L;
    const long double value = 10.0L * std::log10((peak * peak) / mean_squared_error);
    return static_cast<double>(value);
}

Result<double> ssim(const Image& original, const Image& compared) {
    if (!same_dimensions(original, compared) || original.channels().empty()) {
        return Error{ErrorCode::invalid_argument,
                     "Images must have identical non-empty dimensions."};
    }
    constexpr double kC1 = (0.01 * 255.0) * (0.01 * 255.0);
    constexpr double kC2 = (0.03 * 255.0) * (0.03 * 255.0);
    constexpr std::size_t kWindow = 8U;
    const std::size_t width = static_cast<std::size_t>(original.width());
    const std::size_t height = static_cast<std::size_t>(original.height());
    const auto left = original.channels();
    const auto right = compared.channels();
    long double total = 0.0L;
    std::size_t windows = 0U;

    for (std::size_t top = 0U; top < height; top += kWindow) {
        for (std::size_t start_x = 0U; start_x < width; start_x += kWindow) {
            const std::size_t window_width = std::min(kWindow, width - start_x);
            const std::size_t window_height = std::min(kWindow, height - top);
            const std::size_t count = window_width * window_height;
            long double mean_left = 0.0L;
            long double mean_right = 0.0L;
            for (std::size_t y = 0U; y < window_height; ++y) {
                for (std::size_t x = 0U; x < window_width; ++x) {
                    const std::size_t pixel = (top + y) * width + start_x + x;
                    mean_left += gray_at(left, pixel);
                    mean_right += gray_at(right, pixel);
                }
            }
            mean_left /= static_cast<long double>(count);
            mean_right /= static_cast<long double>(count);

            long double variance_left = 0.0L;
            long double variance_right = 0.0L;
            long double covariance = 0.0L;
            for (std::size_t y = 0U; y < window_height; ++y) {
                for (std::size_t x = 0U; x < window_width; ++x) {
                    const std::size_t pixel = (top + y) * width + start_x + x;
                    const long double delta_left =
                        static_cast<long double>(gray_at(left, pixel)) - mean_left;
                    const long double delta_right =
                        static_cast<long double>(gray_at(right, pixel)) - mean_right;
                    variance_left += delta_left * delta_left;
                    variance_right += delta_right * delta_right;
                    covariance += delta_left * delta_right;
                }
            }
            if (count > 1U) {
                const long double divisor = static_cast<long double>(count - 1U);
                variance_left /= divisor;
                variance_right /= divisor;
                covariance /= divisor;
            }

            const long double luminance = (2.0L * mean_left * mean_right + kC1) /
                                          (mean_left * mean_left + mean_right * mean_right + kC1);
            const long double contrast =
                (2.0L * covariance + kC2) / (variance_left + variance_right + kC2);
            total += luminance * contrast;
            ++windows;
        }
    }
    return static_cast<double>(total / static_cast<long double>(windows));
}

Result<std::vector<std::uint8_t>> diff_map(const Image& original, const Image& compared) {
    if (!same_dimensions(original, compared)) {
        return Error{ErrorCode::invalid_argument, "Images must have identical dimensions."};
    }
    try {
        std::vector<std::uint8_t> changed(original.pixel_count(), 0U);
        const auto left = original.channels();
        const auto right = compared.channels();
        for (std::size_t pixel = 0U; pixel < original.pixel_count(); ++pixel) {
            const std::size_t offset = pixel * 3U;
            if (left[offset] != right[offset] || left[offset + 1U] != right[offset + 1U] ||
                left[offset + 2U] != right[offset + 2U]) {
                changed[pixel] = 1U;
            }
        }
        return changed;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate image difference map."};
    }
}

} // namespace stego
