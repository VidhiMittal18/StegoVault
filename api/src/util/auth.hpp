#pragma once

#include <cstddef>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace stegovault::auth {

struct Principal {
    std::string user_id;
    std::string role;
};

struct TokenSettings {
    std::string issuer;
    std::string audience;
    std::string key_id;
    std::string private_key_pem;
    std::string public_key_pem;
    std::chrono::seconds lifetime{std::chrono::minutes(15)};
};

[[nodiscard]] bool valid_email(std::string_view email) noexcept;
[[nodiscard]] bool valid_password(std::string_view password) noexcept;
[[nodiscard]] std::string hash_password(std::string_view password);
[[nodiscard]] bool verify_password(std::string_view password, std::string_view hash) noexcept;
[[nodiscard]] std::string issue_access_token(const TokenSettings& settings,
                                             std::string_view user_id,
                                             std::string_view role,
                                             std::string_view token_id);
[[nodiscard]] std::optional<Principal> verify_access_token(const TokenSettings& settings,
                                                           std::string_view token) noexcept;
[[nodiscard]] std::string random_token(std::size_t bytes);
[[nodiscard]] std::string sha256_hex(std::string_view value);
[[nodiscard]] std::string random_id(std::size_t bytes = 16U);

} // namespace stegovault::auth
