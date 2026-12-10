#include "stego/payload.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    (void)stego::PayloadHeader::parse(std::span<const std::uint8_t>{data, size});
    return 0;
}
