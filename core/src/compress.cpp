#include "stego/compress.hpp"

#include <limits>
#include <new>
#include <sodium.h>
#include <zlib.h>

namespace stego {

Result<std::vector<std::uint8_t>> compress_data(std::span<const std::uint8_t> input) {
    if (input.size() > std::numeric_limits<uLong>::max()) {
        return Error{ErrorCode::resource_limit, "Input is too large for zlib compression."};
    }
    const uLong source_size = static_cast<uLong>(input.size());
    const uLongf bound = compressBound(source_size);
    if (bound > std::numeric_limits<std::size_t>::max()) {
        return Error{ErrorCode::resource_limit,
                     "Compressed output size overflows addressable memory."};
    }
    try {
        std::vector<std::uint8_t> output(static_cast<std::size_t>(bound));
        uLongf output_size = bound;
        const int status =
            compress2(output.data(), &output_size, input.data(), source_size, Z_BEST_COMPRESSION);
        if (status != Z_OK) {
            return Error{ErrorCode::compression_failed, "Unable to compress payload."};
        }
        output.resize(static_cast<std::size_t>(output_size));
        return output;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate compressed payload."};
    }
}

Result<std::vector<std::uint8_t>> decompress_data(std::span<const std::uint8_t> input,
                                                  std::size_t expected_size,
                                                  std::size_t maximum_size) {
    if (expected_size > maximum_size || input.size() > std::numeric_limits<uLong>::max() ||
        expected_size > std::numeric_limits<uLongf>::max()) {
        return Error{ErrorCode::resource_limit,
                     "Decompressed payload exceeds the configured limit."};
    }
    try {
        std::vector<std::uint8_t> output(expected_size);
        uLongf output_size = static_cast<uLongf>(expected_size);
        const int status =
            uncompress(output.data(), &output_size, input.data(), static_cast<uLong>(input.size()));
        if (status != Z_OK || output_size != expected_size) {
            if (!output.empty()) {
                sodium_memzero(output.data(), output.size());
            }
            return Error{ErrorCode::compression_failed, "Compressed payload is invalid."};
        }
        return output;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate decompressed payload."};
    }
}

} // namespace stego
