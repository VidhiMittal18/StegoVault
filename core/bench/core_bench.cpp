#include "stego/image.hpp"
#include "stego/lsb_codec.hpp"
#include "stego/payload.hpp"
#include "stego/placement.hpp"

#include <array>
#include <benchmark/benchmark.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

void BM_LsbCodec(benchmark::State& state) {
    const auto bits = static_cast<std::uint8_t>(state.range(0));
    std::vector<std::uint8_t> carriers(1024U * 1024U, 0xA5U);
    std::vector<std::uint8_t> payload(64U * 1024U, 0x5AU);
    for (auto _ : state) {
        if (bits == 1U) {
            benchmark::DoNotOptimize(stego::LsbCodec<1>::embed(carriers, payload));
        } else if (bits == 2U) {
            benchmark::DoNotOptimize(stego::LsbCodec<2>::embed(carriers, payload));
        } else {
            benchmark::DoNotOptimize(stego::LsbCodec<4>::embed(carriers, payload));
        }
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(payload.size()));
}

void BM_Placement(benchmark::State& state) {
    auto image_result = stego::Image::create(256U, 256U);
    if (!image_result) {
        state.SkipWithError("Unable to allocate benchmark image.");
        return;
    }
    auto image = std::move(image_result).value();
    for (std::size_t i = 0U; i < image.channels().size(); ++i) {
        image.channels()[i] = static_cast<std::uint8_t>((i * 29U + i / 13U) & 0xFFU);
    }
    std::array<std::uint8_t, 32U> seed{};
    for (std::size_t i = 0U; i < seed.size(); ++i) {
        seed[i] = static_cast<std::uint8_t>(i * 7U);
    }
    const auto mode = static_cast<stego::Placement>(state.range(0));
    for (auto _ : state) {
        benchmark::DoNotOptimize(stego::make_placement_plan(image, mode, seed));
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(image.channels().size()));
}

[[nodiscard]] stego::Image make_benchmark_cover() {
    auto image_result = stego::Image::create(512U, 512U);
    if (!image_result) {
        return {};
    }
    auto image = std::move(image_result).value();
    for (std::size_t i = 0U; i < image.channels().size(); ++i) {
        image.channels()[i] = static_cast<std::uint8_t>((i * 73U + i / 11U) & 0xFFU);
    }
    return image;
}

[[nodiscard]] std::vector<std::uint8_t> make_benchmark_payload() {
    std::vector<std::uint8_t> payload(16U * 1024U);
    std::uint32_t state = 0xC0FFEEU;
    for (auto& byte : payload) {
        state = state * 1664525U + 1013904223U;
        byte = static_cast<std::uint8_t>(state >> 24U);
    }
    return payload;
}

void BM_PayloadEncode(benchmark::State& state) {
    auto cover = make_benchmark_cover();
    const auto payload = make_benchmark_payload();
    constexpr std::string_view kBenchmarkPassword{"not-a-real-credential"};
    stego::PayloadOptions options;
    options.placement = static_cast<stego::Placement>(state.range(0));
    options.bits_per_channel = static_cast<std::uint8_t>(state.range(1));
    for (auto _ : state) {
        const auto encoded =
            stego::encode_image(cover, "benchmark.bin", payload, kBenchmarkPassword, options);
        if (!encoded) {
            state.SkipWithError(encoded.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(encoded.value().channels().data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(payload.size()));
}

void BM_PayloadDecode(benchmark::State& state) {
    auto cover = make_benchmark_cover();
    const auto payload = make_benchmark_payload();
    constexpr std::string_view kBenchmarkPassword{"not-a-real-credential"};
    stego::PayloadOptions options;
    options.placement = static_cast<stego::Placement>(state.range(0));
    options.bits_per_channel = static_cast<std::uint8_t>(state.range(1));
    const auto encoded =
        stego::encode_image(cover, "benchmark.bin", payload, kBenchmarkPassword, options);
    if (!encoded) {
        state.SkipWithError(encoded.error().message.c_str());
        return;
    }
    for (auto _ : state) {
        const auto decoded = stego::decode_image(encoded.value(), kBenchmarkPassword);
        if (!decoded) {
            state.SkipWithError(decoded.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(decoded.value().contents.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(payload.size()));
}

BENCHMARK(BM_LsbCodec)->Arg(1)->Arg(2)->Arg(4);
BENCHMARK(BM_Placement)->Arg(0)->Arg(1)->Arg(2);
BENCHMARK(BM_PayloadEncode)
    ->Args({0, 1})
    ->Args({0, 2})
    ->Args({0, 4})
    ->Args({1, 1})
    ->Args({1, 2})
    ->Args({1, 4})
    ->Args({2, 1})
    ->Args({2, 2})
    ->Args({2, 4});
BENCHMARK(BM_PayloadDecode)
    ->Args({0, 1})
    ->Args({0, 2})
    ->Args({0, 4})
    ->Args({1, 1})
    ->Args({1, 2})
    ->Args({1, 4})
    ->Args({2, 1})
    ->Args({2, 2})
    ->Args({2, 4});

} // namespace

BENCHMARK_MAIN();
