#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

int main() {
    std::array<std::uint8_t, 4> pixels{0x11U, 0x22U, 0x33U, 0x44U};
    const std::span<std::uint8_t> view{pixels};

    if (view.size() != pixels.size()) {
        return 1;
    }
    if (view[0] != 0x11U || view[view.size() - 1U] != 0x44U) {
        return 2;
    }

    view[1] = 0xA5U;
    return pixels[1] == 0xA5U ? 0 : 3;
}
