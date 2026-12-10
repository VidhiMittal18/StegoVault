#include "stego/image.hpp"
#include "stego/metrics.hpp"
#include "stego/payload.hpp"

#include <CLI/CLI.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <sodium.h>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <conio.h>
#include <io.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace {

using stego::Error;
using stego::ErrorCode;
using stego::Image;
using stego::ImageFormat;
using stego::Result;

constexpr std::size_t kMaximumFileBytes = 512U * 1024U * 1024U;

class SensitivePassword {
  public:
    explicit SensitivePassword(std::string value) : bytes_(value.begin(), value.end()) {
        if (!value.empty()) {
            sodium_memzero(value.data(), value.size());
        }
    }

    ~SensitivePassword() {
        if (!bytes_.empty()) {
            sodium_memzero(bytes_.data(), bytes_.size());
        }
    }

    SensitivePassword(const SensitivePassword&) = delete;
    SensitivePassword& operator=(const SensitivePassword&) = delete;
    SensitivePassword(SensitivePassword&& other) noexcept : bytes_(std::move(other.bytes_)) {
        other.bytes_.clear();
    }
    SensitivePassword& operator=(SensitivePassword&& other) noexcept {
        if (this != &other) {
            if (!bytes_.empty()) {
                sodium_memzero(bytes_.data(), bytes_.size());
            }
            bytes_ = std::move(other.bytes_);
            other.bytes_.clear();
        }
        return *this;
    }

    [[nodiscard]] std::string_view view() const noexcept {
        return {reinterpret_cast<const char*>(bytes_.data()), bytes_.size()};
    }

  private:
    std::vector<std::uint8_t> bytes_;
};

class VectorWiper {
  public:
    explicit VectorWiper(std::vector<std::uint8_t>& bytes) noexcept : bytes_(bytes) {}
    ~VectorWiper() {
        if (!bytes_.empty()) {
            sodium_memzero(bytes_.data(), bytes_.size());
        }
    }
    VectorWiper(const VectorWiper&) = delete;
    VectorWiper& operator=(const VectorWiper&) = delete;

  private:
    std::vector<std::uint8_t>& bytes_;
};

[[nodiscard]] Result<std::vector<std::uint8_t>> read_file(const std::filesystem::path& path) {
    std::error_code file_error;
    const std::uintmax_t size = std::filesystem::file_size(path, file_error);
    if (file_error) {
        return Error{ErrorCode::io_error, "Unable to inspect input file."};
    }
    if (size > kMaximumFileBytes) {
        return Error{ErrorCode::resource_limit, "Input file exceeds the supported size limit."};
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Error{ErrorCode::io_error, "Unable to open input file."};
    }
    try {
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        if (!bytes.empty()) {
            input.read(reinterpret_cast<char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
        }
        if (!input && !bytes.empty()) {
            return Error{ErrorCode::io_error, "Unable to read complete input file."};
        }
        return bytes;
    } catch (const std::bad_alloc&) {
        return Error{ErrorCode::resource_limit, "Unable to allocate input file memory."};
    }
}

[[nodiscard]] Result<SensitivePassword>
read_password(const std::optional<std::filesystem::path>& password_file) {
    if (password_file.has_value()) {
        std::ifstream input(*password_file, std::ios::binary);
        if (!input) {
            return Error{ErrorCode::io_error, "Unable to read password file."};
        }
        std::string password;
        if (!std::getline(input, password) || password.size() > 4096U) {
            return Error{ErrorCode::invalid_argument,
                         "Password file must contain one line of at most 4096 bytes."};
        }
        if (!password.empty() && password.back() == '\r') {
            password.pop_back();
        }
        if (password.empty()) {
            return Error{ErrorCode::invalid_argument, "Password must not be empty."};
        }
        return SensitivePassword{std::move(password)};
    }

    std::cout << "Password: " << std::flush;
    std::string password;
#if defined(_WIN32)
    if (_isatty(_fileno(stdin)) == 0) {
        return Error{
            ErrorCode::invalid_argument,
            "Password prompt requires a terminal; use --password-file for non-interactive use."};
    }
    for (;;) {
        const int character = _getch();
        if (character == '\r' || character == '\n') {
            break;
        }
        if (character == 3) {
            std::cout << '\n';
            return Error{ErrorCode::invalid_argument, "Password entry was cancelled."};
        }
        if (character == '\b') {
            if (!password.empty()) {
                password.pop_back();
            }
        } else if (character >= 0 && password.size() < 4096U) {
            password.push_back(static_cast<char>(character));
        }
    }
#else
    if (::isatty(STDIN_FILENO) == 0) {
        return Error{
            ErrorCode::invalid_argument,
            "Password prompt requires a terminal; use --password-file for non-interactive use."};
    }
    termios previous{};
    if (tcgetattr(STDIN_FILENO, &previous) != 0) {
        return Error{ErrorCode::io_error, "Unable to configure the terminal password prompt."};
    }
    termios hidden = previous;
    hidden.c_lflag = static_cast<tcflag_t>(hidden.c_lflag & ~static_cast<tcflag_t>(ECHO));
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0) {
        return Error{ErrorCode::io_error, "Unable to disable terminal echo."};
    }
    const bool read_ok = static_cast<bool>(std::getline(std::cin, password));
    const int restore_status = tcsetattr(STDIN_FILENO, TCSAFLUSH, &previous);
    std::cout << '\n';
    if (!read_ok || restore_status != 0 || password.size() > 4096U) {
        if (!password.empty()) {
            sodium_memzero(password.data(), password.size());
        }
        return Error{ErrorCode::io_error, "Unable to read password from terminal."};
    }
#endif
    if (password.empty()) {
        return Error{ErrorCode::invalid_argument, "Password must not be empty."};
    }
    return SensitivePassword{std::move(password)};
}

[[nodiscard]] Result<ImageFormat> output_format(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (extension == ".bmp") {
        return ImageFormat::bmp;
    }
    if (extension == ".png") {
        return ImageFormat::png;
    }
    return Error{ErrorCode::unsupported_format, "Output extension must be .bmp or .png."};
}

[[nodiscard]] std::optional<stego::Placement> parse_placement(const std::string& value) {
    if (value == "seq") {
        return stego::Placement::sequential;
    }
    if (value == "rand") {
        return stego::Placement::randomized;
    }
    if (value == "adaptive") {
        return stego::Placement::adaptive;
    }
    return std::nullopt;
}

[[nodiscard]] bool safe_filename(const std::string& filename) {
    if (filename.empty() || filename == "." || filename == ".." ||
        filename.find('\0') != std::string::npos || filename.find('/') != std::string::npos ||
        filename.find('\\') != std::string::npos) {
        return false;
    }
    return std::filesystem::path(filename).filename() == std::filesystem::path(filename);
}

[[nodiscard]] int report_error(const Error& error) {
    std::cerr << "Error: " << error.message << '\n';
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    CLI::App app{"StegoVault: encrypted BMP/PNG steganography toolkit"};
    app.require_subcommand(1);

    std::string encode_input;
    std::string encode_file;
    std::string encode_output;
    std::string encode_placement{"seq"};
    std::string encode_bits{"1"};
    std::optional<std::filesystem::path> encode_password_file;
    bool encode_prompt = false;
    auto* encode = app.add_subcommand("encode", "Embed an encrypted file into a BMP or PNG image");
    encode->add_option("-i,--input", encode_input, "Cover image")->required();
    encode->add_option("-f,--file", encode_file, "File to hide")->required();
    encode->add_option("-o,--output", encode_output, "Output BMP or PNG")->required();
    encode->add_option("--placement", encode_placement, "seq, rand, or adaptive")
        ->check(CLI::IsMember({"seq", "rand", "adaptive"}));
    encode->add_option("--bits", encode_bits, "Bits per channel (1, 2, or 4)")
        ->check(CLI::IsMember({"1", "2", "4"}));
    encode->add_option("--password-file", encode_password_file, "Read password from a local file");
    encode->add_flag("-p,--prompt", encode_prompt, "Prompt for password without terminal echo");

    std::string decode_input;
    std::string decode_outdir;
    std::optional<std::filesystem::path> decode_password_file;
    bool decode_prompt = false;
    auto* decode =
        app.add_subcommand("decode", "Extract an encrypted file from a BMP or PNG image");
    decode->add_option("-i,--input", decode_input, "Stego image")->required();
    decode->add_option("-o,--outdir", decode_outdir, "Output directory")->required();
    decode->add_option("--password-file", decode_password_file, "Read password from a local file");
    decode->add_flag("-p,--prompt", decode_prompt, "Prompt for password without terminal echo");

    std::string capacity_input;
    std::string capacity_bits;
    auto* capacity = app.add_subcommand("capacity", "Report payload capacity for an image");
    capacity->add_option("-i,--input", capacity_input, "Cover image")->required();
    capacity->add_option("--bits", capacity_bits, "Show one bit depth (1, 2, or 4)")
        ->check(CLI::IsMember({"1", "2", "4"}));

    std::string quality_a;
    std::string quality_b;
    auto* quality = app.add_subcommand("quality", "Compare PSNR and SSIM for two images");
    quality->add_option("-a,--original", quality_a, "Original image")->required();
    quality->add_option("-b,--compared", quality_b, "Image to compare")->required();

    std::string diff_a;
    std::string diff_b;
    std::string diff_output;
    auto* diff = app.add_subcommand("diff", "Write a PNG difference heatmap");
    diff->add_option("-a,--original", diff_a, "Original image")->required();
    diff->add_option("-b,--compared", diff_b, "Image to compare")->required();
    diff->add_option("-o,--output", diff_output, "Output heatmap PNG")->required();

    try {
        app.parse(argc, argv);
    } catch (const CLI::ParseError& error) {
        return app.exit(error);
    }

    if (encode->parsed()) {
        auto cover_result = stego::load_image(encode_input);
        if (!cover_result) {
            return report_error(cover_result.error());
        }
        auto file_result = read_file(encode_file);
        if (!file_result) {
            return report_error(file_result.error());
        }
        VectorWiper file_wiper{file_result.value()};
        auto password_result = read_password(encode_password_file);
        if (!password_result) {
            return report_error(password_result.error());
        }
        auto format_result = output_format(encode_output);
        if (!format_result) {
            return report_error(format_result.error());
        }
        const auto placement = parse_placement(encode_placement);
        const auto bits = static_cast<std::uint8_t>(std::stoi(encode_bits));
        if (!placement.has_value()) {
            return report_error({ErrorCode::invalid_argument, "Unsupported placement mode."});
        }
        stego::PayloadOptions options;
        options.placement = *placement;
        options.bits_per_channel = bits;
        auto encoded = stego::encode_image(
            cover_result.value(), std::filesystem::path(encode_file).filename().string(),
            file_result.value(), password_result.value().view(), options);
        if (!encoded) {
            return report_error(encoded.error());
        }
        auto saved = encoded.value().save(encode_output, format_result.value());
        if (!saved) {
            return report_error(saved.error());
        }
        std::cout << "Encoded image written successfully.\n";
        return 0;
    }

    if (decode->parsed()) {
        auto image = stego::load_image(decode_input);
        if (!image) {
            return report_error(image.error());
        }
        auto password = read_password(decode_password_file);
        if (!password) {
            return report_error(password.error());
        }
        auto payload = stego::decode_image(image.value(), password.value().view());
        if (!payload) {
            return report_error(payload.error());
        }
        VectorWiper payload_wiper{payload.value().contents};
        if (!safe_filename(payload.value().filename)) {
            return report_error(
                {ErrorCode::invalid_argument, "Embedded filename is not a safe output filename."});
        }
        std::error_code directory_error;
        std::filesystem::create_directories(decode_outdir, directory_error);
        if (directory_error) {
            return report_error({ErrorCode::io_error, "Unable to create output directory."});
        }
        const std::filesystem::path output_path =
            std::filesystem::path(decode_outdir) / payload.value().filename;
        std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
        if (!output) {
            return report_error({ErrorCode::io_error, "Unable to create extracted output file."});
        }
        output.write(reinterpret_cast<const char*>(payload.value().contents.data()),
                     static_cast<std::streamsize>(payload.value().contents.size()));
        if (!output) {
            return report_error({ErrorCode::io_error, "Unable to write extracted output file."});
        }
        std::cout << "Decoded file written successfully.\n";
        return 0;
    }

    if (capacity->parsed()) {
        auto image = stego::load_image(capacity_input);
        if (!image) {
            return report_error(image.error());
        }
        const std::array<std::uint8_t, 3U> bit_depths{1U, 2U, 4U};
        for (const std::uint8_t bits : bit_depths) {
            if (!capacity_bits.empty() && capacity_bits != std::to_string(bits)) {
                continue;
            }
            std::cout << static_cast<unsigned int>(bits)
                      << "-bit: " << stego::image_capacity_bytes(image.value(), bits) << " bytes\n";
        }
        return 0;
    }

    if (quality->parsed()) {
        auto original = stego::load_image(quality_a);
        auto compared = stego::load_image(quality_b);
        if (!original) {
            return report_error(original.error());
        }
        if (!compared) {
            return report_error(compared.error());
        }
        const auto psnr = stego::psnr(original.value(), compared.value());
        const auto ssim = stego::ssim(original.value(), compared.value());
        if (!psnr) {
            return report_error(psnr.error());
        }
        if (!ssim) {
            return report_error(ssim.error());
        }
        std::cout << "PSNR: " << psnr.value() << " dB\n";
        std::cout << "SSIM: " << ssim.value() << '\n';
        return 0;
    }

    if (diff->parsed()) {
        auto original = stego::load_image(diff_a);
        auto compared = stego::load_image(diff_b);
        if (!original) {
            return report_error(original.error());
        }
        if (!compared) {
            return report_error(compared.error());
        }
        const auto difference = stego::diff_map(original.value(), compared.value());
        if (!difference) {
            return report_error(difference.error());
        }
        std::vector<std::uint8_t> rgb(original.value().pixel_count() * 3U, 0U);
        for (std::size_t pixel = 0U; pixel < difference.value().size(); ++pixel) {
            if (difference.value()[pixel] != 0U) {
                rgb[pixel * 3U] = 255U;
            }
        }
        std::vector<std::uint8_t> alpha(original.value().alpha().begin(),
                                        original.value().alpha().end());
        const Image heatmap{original.value().width(), original.value().height(), std::move(rgb),
                            std::move(alpha)};
        auto saved = heatmap.save(diff_output, ImageFormat::png);
        if (!saved) {
            return report_error(saved.error());
        }
        std::cout << "Difference heatmap written successfully.\n";
        return 0;
    }

    return 0;
}
