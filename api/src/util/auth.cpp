#include "util/auth.hpp"

#include <json/json.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace stegovault::auth {
namespace {

using BioPtr = std::unique_ptr<BIO, decltype(&BIO_free)>;
using KeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using DigestContextPtr = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

[[nodiscard]] std::string base64url_encode(const unsigned char* data, std::size_t size) {
    if (size > static_cast<std::size_t>(INT_MAX)) {
        throw std::runtime_error("JWT component is too large");
    }
    std::string encoded(4U * ((size + 2U) / 3U) + 1U, '\0');
    const int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(encoded.data()), data, static_cast<int>(size));
    if (written < 0) {
        throw std::runtime_error("base64 encoding failed");
    }
    encoded.resize(static_cast<std::size_t>(written));
    std::replace(encoded.begin(), encoded.end(), '+', '-');
    std::replace(encoded.begin(), encoded.end(), '/', '_');
    while (!encoded.empty() && encoded.back() == '=') {
        encoded.pop_back();
    }
    return encoded;
}

[[nodiscard]] std::vector<unsigned char> base64url_decode(std::string_view encoded) {
    if (encoded.empty() || encoded.size() > 16384U ||
        encoded.size() % 4U == 1U ||
        !std::all_of(encoded.begin(), encoded.end(), [](const unsigned char ch) {
            return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                   (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        })) {
        throw std::runtime_error("invalid JWT encoding");
    }

    std::string padded(encoded);
    std::replace(padded.begin(), padded.end(), '-', '+');
    std::replace(padded.begin(), padded.end(), '_', '/');
    while (padded.size() % 4U != 0U) {
        padded.push_back('=');
    }
    std::vector<unsigned char> decoded(3U * (padded.size() / 4U));
    const int written = EVP_DecodeBlock(decoded.data(),
                                        reinterpret_cast<const unsigned char*>(padded.data()),
                                        static_cast<int>(padded.size()));
    if (written < 0) {
        throw std::runtime_error("invalid JWT encoding");
    }
    std::size_t output_size = static_cast<std::size_t>(written);
    if (!padded.empty() && padded.back() == '=') {
        --output_size;
    }
    if (padded.size() > 1U && padded[padded.size() - 2U] == '=') {
        --output_size;
    }
    decoded.resize(output_size);
    return decoded;
}

[[nodiscard]] Json::Value parse_json(std::string_view input) {
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    Json::Value value;
    std::string errors;
    auto reader = std::unique_ptr<Json::CharReader>(builder.newCharReader());
    if (!reader->parse(input.data(), input.data() + input.size(), &value, &errors) ||
        !value.isObject()) {
        throw std::runtime_error("invalid JWT JSON");
    }
    return value;
}

[[nodiscard]] std::string json_string(const Json::Value& value) {
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, value);
}

[[nodiscard]] KeyPtr read_key(std::string_view pem, bool private_key) {
    if (pem.empty() || pem.size() > static_cast<std::size_t>(INT_MAX)) {
        throw std::runtime_error("JWT key is empty or too large");
    }
    BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
    if (!bio) {
        throw std::runtime_error("unable to read JWT key");
    }
    EVP_PKEY* key = private_key ? PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr)
                                : PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr);
    KeyPtr result(key, EVP_PKEY_free);
    if (!result || EVP_PKEY_base_id(result.get()) != EVP_PKEY_RSA ||
        EVP_PKEY_get_bits(result.get()) < 2048) {
        throw std::runtime_error("JWT keys must be RSA with at least 2048 bits");
    }
    return result;
}

[[nodiscard]] std::string sign_rs256(std::string_view key_pem, std::string_view message) {
    auto key = read_key(key_pem, true);
    DigestContextPtr context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context ||
        EVP_DigestSignInit(context.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1 ||
        EVP_DigestSignUpdate(context.get(), message.data(), message.size()) != 1) {
        throw std::runtime_error("JWT signing initialization failed");
    }
    std::size_t signature_size = 0U;
    if (EVP_DigestSignFinal(context.get(), nullptr, &signature_size) != 1) {
        throw std::runtime_error("JWT signing failed");
    }
    std::vector<unsigned char> signature(signature_size);
    if (EVP_DigestSignFinal(context.get(), signature.data(), &signature_size) != 1) {
        throw std::runtime_error("JWT signing failed");
    }
    return base64url_encode(signature.data(), signature_size);
}

[[nodiscard]] bool verify_rs256(std::string_view key_pem, std::string_view message,
                                const std::vector<unsigned char>& signature) {
    auto key = read_key(key_pem, false);
    DigestContextPtr context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context ||
        EVP_DigestVerifyInit(context.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1 ||
        EVP_DigestVerifyUpdate(context.get(), message.data(), message.size()) != 1) {
        return false;
    }
    return EVP_DigestVerifyFinal(context.get(), signature.data(), signature.size()) == 1;
}

[[nodiscard]] std::string hex_encode(const unsigned char* bytes, std::size_t size) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result(size * 2U, '\0');
    for (std::size_t i = 0; i < size; ++i) {
        result[i * 2U] = digits[bytes[i] >> 4U];
        result[i * 2U + 1U] = digits[bytes[i] & 0x0fU];
    }
    return result;
}

} // namespace

bool valid_email(std::string_view email) noexcept {
    if (email.empty() || email.size() > 254U ||
        std::any_of(email.begin(), email.end(), [](const unsigned char ch) {
            return std::isspace(ch) != 0 || std::iscntrl(ch) != 0;
        })) {
        return false;
    }
    const auto at = email.find('@');
    return at != std::string_view::npos && at != 0U && at + 1U < email.size() &&
           email.find('@', at + 1U) == std::string_view::npos &&
           email.find('.', at + 1U) != std::string_view::npos &&
           email.back() != '.';
}

bool valid_password(std::string_view password) noexcept {
    static constexpr std::array<std::string_view, 8U> common{
        "1234567890", "password1", "Password123", "qwerty1234",
        "letmein123", "abc1234567", "welcome123", "iloveyou123"};
    if (password.size() < 10U || password.size() > 1024U) {
        return false;
    }
    return std::find(common.begin(), common.end(), password) == common.end();
}

std::string hash_password(std::string_view password) {
    if (!valid_password(password)) {
        throw std::invalid_argument("password does not meet the minimum password policy");
    }
    if (sodium_init() < 0) {
        throw std::runtime_error("libsodium initialization failed");
    }
    std::array<char, crypto_pwhash_STRBYTES> hash{};
    if (crypto_pwhash_str(hash.data(), password.data(),
                          static_cast<unsigned long long>(password.size()),
                          crypto_pwhash_OPSLIMIT_INTERACTIVE,
                          crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0) {
        throw std::runtime_error("password hashing failed");
    }
    return hash.data();
}

bool verify_password(std::string_view password, std::string_view hash) noexcept {
    if (sodium_init() < 0 || hash.empty() || hash.size() >= crypto_pwhash_STRBYTES ||
        password.size() > 1024U) {
        return false;
    }
    const std::string terminated_hash(hash);
    return crypto_pwhash_str_verify(terminated_hash.c_str(), password.data(),
                                    static_cast<unsigned long long>(password.size())) == 0;
}

std::string issue_access_token(const TokenSettings& settings, std::string_view user_id,
                               std::string_view role, std::string_view token_id) {
    if (settings.issuer.empty() || settings.audience.empty() || settings.key_id.empty() ||
        user_id.empty() || token_id.empty() ||
        (role != "user" && role != "admin") || settings.lifetime.count() <= 0) {
        throw std::invalid_argument("incomplete access-token settings");
    }

    const auto now = std::chrono::system_clock::now();
    const auto issued = std::chrono::duration_cast<std::chrono::seconds>(
                            now.time_since_epoch())
                            .count();
    Json::Value header(Json::objectValue);
    header["alg"] = "RS256";
    header["typ"] = "JWT";
    header["kid"] = settings.key_id;
    Json::Value claims(Json::objectValue);
    claims["iss"] = settings.issuer;
    claims["sub"] = std::string(user_id);
    claims["aud"] = settings.audience;
    claims["exp"] = static_cast<Json::Int64>(issued + settings.lifetime.count());
    claims["iat"] = static_cast<Json::Int64>(issued);
    claims["jti"] = std::string(token_id);
    claims["role"] = std::string(role);

    const auto header_json = json_string(header);
    const auto claims_json = json_string(claims);
    const std::string signing_input =
        base64url_encode(reinterpret_cast<const unsigned char*>(header_json.data()),
                         header_json.size()) +
        "." +
        base64url_encode(reinterpret_cast<const unsigned char*>(claims_json.data()),
                         claims_json.size());
    return signing_input + "." + sign_rs256(settings.private_key_pem, signing_input);
}

std::optional<Principal> verify_access_token(const TokenSettings& settings,
                                             std::string_view token) noexcept {
    try {
        if (token.empty() || token.size() > 16384U) {
            return std::nullopt;
        }
        const auto first_dot = token.find('.');
        const auto second_dot = first_dot == std::string_view::npos
                                    ? std::string_view::npos
                                    : token.find('.', first_dot + 1U);
        if (first_dot == std::string_view::npos || second_dot == std::string_view::npos ||
            token.find('.', second_dot + 1U) != std::string_view::npos) {
            return std::nullopt;
        }
        const auto header_bytes = base64url_decode(token.substr(0U, first_dot));
        const auto header = parse_json(std::string_view(
            reinterpret_cast<const char*>(header_bytes.data()), header_bytes.size()));
        if (!header.isMember("alg") || header["alg"].asString() != "RS256" ||
            !header.isMember("kid") || header["kid"].asString() != settings.key_id) {
            return std::nullopt;
        }
        const auto claims_bytes = base64url_decode(
            token.substr(first_dot + 1U, second_dot - first_dot - 1U));
        const auto claims = parse_json(std::string_view(
            reinterpret_cast<const char*>(claims_bytes.data()), claims_bytes.size()));
        const auto signature = base64url_decode(token.substr(second_dot + 1U));
        const auto signing_input = token.substr(0U, second_dot);
        if (!verify_rs256(settings.public_key_pem, signing_input, signature) ||
            !claims.isMember("iss") || claims["iss"].asString() != settings.issuer ||
            !claims.isMember("aud") || claims["aud"].asString() != settings.audience ||
            !claims.isMember("sub") || !claims["sub"].isString() ||
            !claims.isMember("role") || !claims["role"].isString() ||
            !claims.isMember("exp") || !claims["exp"].isIntegral() ||
            !claims.isMember("iat") || !claims["iat"].isIntegral() ||
            !claims.isMember("jti") || !claims["jti"].isString()) {
            return std::nullopt;
        }
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
        if (claims["exp"].asInt64() <= now || claims["iat"].asInt64() > now + 30 ||
            claims["jti"].asString().empty() ||
            (claims["role"].asString() != "user" && claims["role"].asString() != "admin")) {
            return std::nullopt;
        }
        return Principal{claims["sub"].asString(), claims["role"].asString()};
    } catch (...) {
        return std::nullopt;
    }
}

std::string random_token(std::size_t bytes) {
    if (bytes == 0U || bytes > 1024U) {
        throw std::invalid_argument("random token size is invalid");
    }
    if (sodium_init() < 0) {
        throw std::runtime_error("libsodium initialization failed");
    }
    std::vector<unsigned char> random(bytes);
    randombytes_buf(random.data(), random.size());
    std::string encoded(4U * ((bytes + 2U) / 3U) + 1U, '\0');
    sodium_bin2base64(encoded.data(), encoded.size(), random.data(), random.size(),
                      sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    sodium_memzero(random.data(), random.size());
    encoded.resize(std::strlen(encoded.c_str()));
    return encoded;
}

std::string sha256_hex(std::string_view value) {
    std::array<unsigned char, crypto_hash_sha256_BYTES> digest{};
    crypto_hash_sha256(digest.data(), reinterpret_cast<const unsigned char*>(value.data()),
                       static_cast<unsigned long long>(value.size()));
    return hex_encode(digest.data(), digest.size());
}

std::string random_id(std::size_t bytes) {
    return sha256_hex(random_token(bytes)).substr(0U, bytes * 2U);
}

} // namespace stegovault::auth
