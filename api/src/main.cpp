#include "util/auth.hpp"

#include "stego/metrics.hpp"
#include "stego/payload.hpp"

#include <drogon/drogon.h>
#include <json/json.h>
#include <sodium.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef STEGOVAULT_DEFAULT_MIGRATIONS_DIR
#define STEGOVAULT_DEFAULT_MIGRATIONS_DIR "api/migrations"
#endif

namespace {

using Callback = std::function<void(const drogon::HttpResponsePtr&)>;
using RequestPtr = drogon::HttpRequestPtr;
using ResponsePtr = drogon::HttpResponsePtr;

constexpr std::size_t kMaxImageBytes = 10U * 1000U * 1000U;
constexpr std::size_t kMaxSecretBytes = 5U * 1000U * 1000U;
constexpr std::size_t kMaxRequestBytes = kMaxImageBytes * 2U + kMaxSecretBytes + 1024U;

struct RuntimeConfig {
    std::string database_host;
    unsigned short database_port{};
    std::string database_name;
    std::string database_user;
    std::string database_password;
    unsigned short http_port{};
    stegovault::auth::TokenSettings tokens;
};

struct Upload {
    std::string name;
    std::string contents;
};

class RequestFiles {
  public:
    RequestFiles() {
        directory_ = std::filesystem::temp_directory_path() /
                     ("stegovault-api-" + stegovault::auth::random_id());
        std::filesystem::create_directory(directory_);
    }

    ~RequestFiles() {
        std::error_code ignored;
        std::filesystem::remove_all(directory_, ignored);
    }

    [[nodiscard]] std::filesystem::path write(std::string_view name,
                                              std::string_view contents) const {
        const auto path = directory_ / std::string(name);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!output) {
            throw std::runtime_error("unable to stage upload");
        }
        return path;
    }

  private:
    std::filesystem::path directory_;
};

[[nodiscard]] std::string environment(const char* key, std::string fallback = {}) {
    const char* value = std::getenv(key);
    return value == nullptr ? std::move(fallback) : std::string(value);
}

[[nodiscard]] std::string required_environment(const char* key) {
    auto value = environment(key);
    if (value.empty()) {
        throw std::runtime_error(std::string("missing required environment variable ") + key);
    }
    return value;
}

[[nodiscard]] std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("unable to read configured JWT key file");
    }
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

[[nodiscard]] unsigned short parse_port(const std::string& value, const char* name) {
    unsigned int parsed = 0U;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
        parsed == 0U || parsed > 65535U) {
        throw std::runtime_error(std::string("invalid port in ") + name);
    }
    return static_cast<unsigned short>(parsed);
}

[[nodiscard]] RuntimeConfig load_config() {
    RuntimeConfig config;
    config.database_host = environment("STEGOVAULT_DB_HOST", "127.0.0.1");
    config.database_port = parse_port(environment("STEGOVAULT_DB_PORT", "5432"),
                                      "STEGOVAULT_DB_PORT");
    config.database_name = environment("STEGOVAULT_DB_NAME", "stegovault");
    config.database_user = environment("STEGOVAULT_DB_USER", "stegovault");
    config.database_password = required_environment("STEGOVAULT_DB_PASSWORD");
    config.http_port =
        parse_port(environment("STEGOVAULT_HTTP_PORT", "8080"), "STEGOVAULT_HTTP_PORT");
    config.tokens.issuer = environment("STEGOVAULT_JWT_ISSUER", "stegovault-api");
    config.tokens.audience = environment("STEGOVAULT_JWT_AUDIENCE", "stegovault");
    config.tokens.key_id = environment("STEGOVAULT_JWT_KEY_ID", "local-1");
    config.tokens.private_key_pem =
        read_file(required_environment("STEGOVAULT_JWT_PRIVATE_KEY_FILE"));
    config.tokens.public_key_pem =
        read_file(required_environment("STEGOVAULT_JWT_PUBLIC_KEY_FILE"));
    return config;
}

[[nodiscard]] std::string uuid() {
    auto raw = stegovault::auth::random_id();
    return raw.substr(0U, 8U) + "-" + raw.substr(8U, 4U) + "-4" + raw.substr(13U, 3U) +
           "-a" + raw.substr(17U, 3U) + "-" + raw.substr(20U, 12U);
}

[[nodiscard]] std::string request_id() {
    return uuid();
}

void log_request(std::string_view request, std::string_view route, int status) {
    Json::Value event(Json::objectValue);
    event["event"] = "http_request_completed";
    event["request_id"] = std::string(request);
    event["route"] = std::string(route);
    event["status"] = status;
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    std::clog << Json::writeString(builder, event) << '\n';
}

[[nodiscard]] ResponsePtr json_response(Json::Value body, int status,
                                        std::string_view request,
                                        std::string_view route) {
    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
    response->setStatusCode(static_cast<drogon::HttpStatusCode>(status));
    response->addHeader("X-Request-ID", std::string(request));
    log_request(request, route, status);
    return response;
}

[[nodiscard]] ResponsePtr error_response(std::string_view code, std::string_view message,
                                         int status, std::string_view request,
                                         std::string_view route) {
    Json::Value body(Json::objectValue);
    body["error"]["code"] = std::string(code);
    body["error"]["message"] = std::string(message);
    body["error"]["request_id"] = std::string(request);
    return json_response(std::move(body), status, request, route);
}

[[nodiscard]] ResponsePtr binary_response(std::string contents, std::string_view request,
                                          std::string_view route,
                                          std::string_view content_type =
                                              "application/octet-stream") {
    auto response = drogon::HttpResponse::newHttpResponse();
    response->setStatusCode(drogon::k200OK);
    response->setContentTypeString(std::string(content_type));
    response->setBody(std::move(contents));
    response->addHeader("X-Request-ID", std::string(request));
    log_request(request, route, 200);
    return response;
}

[[nodiscard]] std::optional<Json::Value> json_body(const RequestPtr& request) {
    const auto body = request->getJsonObject();
    if (!body || !body->isObject()) {
        return std::nullopt;
    }
    return *body;
}

[[nodiscard]] std::optional<Upload> upload(const drogon::MultiPartParser& parser,
                                           std::string_view item_name) {
    for (const auto& file : parser.getFiles()) {
        if (file.getItemName() == item_name) {
            return Upload{file.getFileName(), std::string(file.fileContent())};
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::string form_value(const drogon::MultiPartParser& parser,
                                     std::string_view key) {
    const auto& parameters = parser.getParameters();
    const auto value = parameters.find(std::string(key));
    return value == parameters.end() ? std::string{} : value->second;
}

[[nodiscard]] std::string normalized_email(std::string email) {
    std::transform(email.begin(), email.end(), email.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return email;
}

[[nodiscard]] std::string file_name(std::string name) {
    const auto separator = name.find_last_of("/\\");
    if (separator != std::string::npos) {
        name.erase(0U, separator + 1U);
    }
    std::string safe;
    safe.reserve(name.size());
    for (const char raw_ch : name) {
        const auto ch = static_cast<unsigned char>(raw_ch);
        if (std::isalnum(ch) != 0 || ch == '.' || ch == '_' || ch == '-') {
            safe.push_back(static_cast<char>(ch));
        }
    }
    if (safe.empty() || safe == "." || safe == ".." || safe.size() > 128U) {
        return "payload.bin";
    }
    return safe;
}

[[nodiscard]] std::optional<stego::ImageFormat> image_format(std::string_view data) {
    static constexpr std::array<unsigned char, 8U> png_signature{
        0x89U, 'P', 'N', 'G', 0x0dU, 0x0aU, 0x1aU, 0x0aU};
    if (data.size() >= png_signature.size() &&
        std::equal(png_signature.begin(), png_signature.end(),
                   reinterpret_cast<const unsigned char*>(data.data()))) {
        return stego::ImageFormat::png;
    }
    if (data.size() >= 2U && data[0] == 'B' && data[1] == 'M') {
        return stego::ImageFormat::bmp;
    }
    return std::nullopt;
}

[[nodiscard]] std::string base64_encode(std::span<const std::uint8_t> bytes) {
    std::string encoded(4U * ((bytes.size() + 2U) / 3U) + 1U, '\0');
    sodium_bin2base64(encoded.data(), encoded.size(), bytes.data(), bytes.size(),
                      sodium_base64_VARIANT_ORIGINAL);
    encoded.resize(std::strlen(encoded.c_str()));
    return encoded;
}

[[nodiscard]] std::string refresh_cookie(std::string_view token) {
    return "refresh_token=" + std::string(token) +
           "; HttpOnly; Secure; SameSite=Strict; Path=/api/v1/auth; Max-Age=604800";
}

void attach_refresh_cookie(const ResponsePtr& response, std::string_view token) {
    response->addHeader("Set-Cookie", refresh_cookie(token));
}

void expire_refresh_cookie(const ResponsePtr& response) {
    response->addHeader("Set-Cookie",
                        "refresh_token=; HttpOnly; Secure; SameSite=Strict; "
                        "Path=/api/v1/auth; Max-Age=0");
}

[[nodiscard]] std::optional<stegovault::auth::Principal> principal(
    const RequestPtr& request, const RuntimeConfig& config) {
    const auto authorization = request->getHeader("authorization");
    constexpr std::string_view prefix = "Bearer ";
    if (authorization.size() <= prefix.size() ||
        std::string_view(authorization).substr(0U, prefix.size()) != prefix) {
        return std::nullopt;
    }
    return stegovault::auth::verify_access_token(
        config.tokens, std::string_view(authorization).substr(prefix.size()));
}

[[nodiscard]] std::string migration_dir() {
    return environment("STEGOVAULT_MIGRATIONS_DIR", STEGOVAULT_DEFAULT_MIGRATIONS_DIR);
}

void run_migrations(const drogon::orm::DbClientPtr& database) {
    database->execSqlSync(
        "CREATE TABLE IF NOT EXISTS schema_migrations ("
        "version TEXT PRIMARY KEY, applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW())");
    const std::filesystem::path directory(migration_dir());
    if (!std::filesystem::is_directory(directory)) {
        throw std::runtime_error("database migrations directory was not found");
    }
    std::vector<std::filesystem::path> migrations;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.is_regular_file() && entry.path().extension() == ".sql") {
            migrations.push_back(entry.path());
        }
    }
    std::sort(migrations.begin(), migrations.end());
    for (const auto& migration : migrations) {
        const auto name = migration.filename().string();
        const auto applied =
            database->execSqlSync("SELECT 1 FROM schema_migrations WHERE version=$1", name);
        if (!applied.empty()) {
            continue;
        }
        const auto sql = read_file(migration);
        std::stringstream statements(sql);
        std::string statement;
        std::vector<std::string> pending;
        while (std::getline(statements, statement, ';')) {
            if (statement.find_first_not_of(" \t\r\n") != std::string::npos) {
                pending.push_back(statement);
            }
        }
        for (const auto& item : pending) {
            database->execSqlSync(item);
        }
        database->execSqlSync("INSERT INTO schema_migrations(version) VALUES($1)", name);
    }
}

void issue_session(const drogon::orm::DbClientPtr& database, const RuntimeConfig& config,
                   const std::string& user_id, const std::string& role,
                   std::string_view request_id_value, std::string_view route,
                   const Callback& callback) {
    const auto refresh = stegovault::auth::random_token(32U);
    const auto family = uuid();
    const auto jti = uuid();
    const auto access =
        stegovault::auth::issue_access_token(config.tokens, user_id, role, jti);
    database->execSqlSync(
        "INSERT INTO refresh_tokens(token_hash, family_id, user_id, expires_at) "
        "VALUES($1, $2::uuid, $3::uuid, NOW() + INTERVAL '7 days')",
        stegovault::auth::sha256_hex(refresh), family, user_id);
    Json::Value body(Json::objectValue);
    body["access_token"] = access;
    body["token_type"] = "Bearer";
    body["expires_in"] = static_cast<Json::Int64>(config.tokens.lifetime.count());
    auto response = json_response(std::move(body), 200, request_id_value, route);
    attach_refresh_cookie(response, refresh);
    callback(response);
}

void register_routes(const RuntimeConfig& config, const drogon::orm::DbClientPtr& database) {
    auto& app = drogon::app();

    app.registerHandler(
        "/api/v1/health",
        [](const RequestPtr&, Callback&& callback) {
            const auto rid = request_id();
            Json::Value body(Json::objectValue);
            body["status"] = "ok";
            callback(json_response(std::move(body), 200, rid, "GET /api/v1/health"));
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/ready",
        [database](const RequestPtr&, Callback&& callback) {
            const auto rid = request_id();
            try {
                (void)database->execSqlSync("SELECT 1");
                Json::Value body(Json::objectValue);
                body["status"] = "ready";
                callback(json_response(std::move(body), 200, rid, "GET /api/v1/ready"));
            } catch (const std::exception&) {
                callback(error_response("not_ready", "Database is unavailable.", 503, rid,
                                        "GET /api/v1/ready"));
            }
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/auth/register",
        [&config, database](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            const auto body = json_body(request);
            if (!body || !(*body)["email"].isString() || !(*body)["password"].isString()) {
                callback(error_response("invalid_request", "Email and password are required.",
                                        400, rid, "POST /api/v1/auth/register"));
                return;
            }
            auto email = normalized_email((*body)["email"].asString());
            const auto password = (*body)["password"].asString();
            if (!stegovault::auth::valid_email(email) ||
                !stegovault::auth::valid_password(password)) {
                callback(error_response(
                    "invalid_request",
                    "Provide a valid email and a password of at least 10 characters that is not common.",
                    400, rid, "POST /api/v1/auth/register"));
                return;
            }
            try {
                const auto password_hash = stegovault::auth::hash_password(password);
                const auto user = database->execSqlSync(
                    "INSERT INTO users(email, password_hash) VALUES($1, $2) "
                    "ON CONFLICT (email) DO NOTHING "
                    "RETURNING id::text AS id, role",
                    email, password_hash);
                if (user.empty()) {
                    callback(error_response("email_unavailable",
                                            "An account with that email may already exist.",
                                            409, rid, "POST /api/v1/auth/register"));
                    return;
                }
                issue_session(database, config, user[0]["id"].as<std::string>(),
                              user[0]["role"].as<std::string>(), rid,
                              "POST /api/v1/auth/register", callback);
            } catch (const std::exception&) {
                callback(error_response("server_error", "Unable to register account.", 500, rid,
                                        "POST /api/v1/auth/register"));
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/auth/login",
        [&config, database](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            const auto body = json_body(request);
            if (!body || !(*body)["email"].isString() || !(*body)["password"].isString()) {
                callback(error_response("invalid_request", "Email and password are required.",
                                        400, rid, "POST /api/v1/auth/login"));
                return;
            }
            const auto email = normalized_email((*body)["email"].asString());
            const auto password = (*body)["password"].asString();
            try {
                const auto users = database->execSqlSync(
                    "SELECT id::text AS id, role, COALESCE(password_hash, '') AS password_hash "
                    "FROM users "
                    "WHERE email=$1 AND disabled_at IS NULL",
                    email);
                static const std::string dummy_hash = stegovault::auth::hash_password(
                    "stegovault-internal-dummy-password");
                const bool valid = !users.empty() &&
                                   stegovault::auth::verify_password(
                                       password, users[0]["password_hash"].as<std::string>());
                if (users.empty()) {
                    (void)stegovault::auth::verify_password(password, dummy_hash);
                }
                if (!valid) {
                    callback(error_response("invalid_credentials", "Email or password is incorrect.",
                                            401, rid, "POST /api/v1/auth/login"));
                    return;
                }
                issue_session(database, config, users[0]["id"].as<std::string>(),
                              users[0]["role"].as<std::string>(), rid,
                              "POST /api/v1/auth/login", callback);
            } catch (const std::exception&) {
                callback(error_response("server_error", "Unable to log in.", 500, rid,
                                        "POST /api/v1/auth/login"));
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/auth/refresh",
        [&config, database](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            const auto old_refresh = request->getCookie("refresh_token");
            if (old_refresh.empty()) {
                auto response = error_response("invalid_refresh_token", "Refresh token is invalid.",
                                               401, rid, "POST /api/v1/auth/refresh");
                expire_refresh_cookie(response);
                callback(response);
                return;
            }
            try {
                const auto next_refresh = stegovault::auth::random_token(32U);
                const auto rotated = database->execSqlSync(
                    "WITH rotated AS ("
                    " UPDATE refresh_tokens SET used_at=NOW() "
                    " WHERE token_hash=$1 AND used_at IS NULL AND revoked_at IS NULL "
                    " AND expires_at>NOW() RETURNING user_id, family_id"
                    "), inserted AS ("
                    " INSERT INTO refresh_tokens(token_hash, family_id, user_id, expires_at) "
                    " SELECT $2, family_id, user_id, NOW() + INTERVAL '7 days' FROM rotated "
                    " RETURNING user_id, family_id"
                    ") SELECT user_id::text AS id, family_id::text AS family_id FROM inserted",
                    stegovault::auth::sha256_hex(old_refresh),
                    stegovault::auth::sha256_hex(next_refresh));
                if (rotated.empty()) {
                    const auto previous = database->execSqlSync(
                        "SELECT family_id::text AS family_id, used_at IS NOT NULL AS was_used "
                        "FROM refresh_tokens WHERE token_hash=$1",
                        stegovault::auth::sha256_hex(old_refresh));
                    if (!previous.empty() && previous[0]["was_used"].as<bool>()) {
                        database->execSqlSync(
                            "UPDATE refresh_tokens SET revoked_at=NOW() "
                            "WHERE family_id=$1::uuid AND revoked_at IS NULL",
                            previous[0]["family_id"].as<std::string>());
                    }
                    auto response =
                        error_response("invalid_refresh_token", "Refresh token is invalid.", 401,
                                       rid, "POST /api/v1/auth/refresh");
                    expire_refresh_cookie(response);
                    callback(response);
                    return;
                }
                const auto user = database->execSqlSync(
                    "SELECT role FROM users WHERE id=$1::uuid AND disabled_at IS NULL",
                    rotated[0]["id"].as<std::string>());
                if (user.empty()) {
                    database->execSqlSync(
                        "UPDATE refresh_tokens SET revoked_at=NOW() "
                        "WHERE family_id=$1::uuid AND revoked_at IS NULL",
                        rotated[0]["family_id"].as<std::string>());
                    auto response =
                        error_response("invalid_refresh_token", "Refresh token is invalid.", 401,
                                       rid, "POST /api/v1/auth/refresh");
                    expire_refresh_cookie(response);
                    callback(response);
                    return;
                }
                const auto access = stegovault::auth::issue_access_token(
                    config.tokens, rotated[0]["id"].as<std::string>(),
                    user[0]["role"].as<std::string>(), uuid());
                Json::Value body(Json::objectValue);
                body["access_token"] = access;
                body["token_type"] = "Bearer";
                body["expires_in"] =
                    static_cast<Json::Int64>(config.tokens.lifetime.count());
                auto response = json_response(std::move(body), 200, rid,
                                              "POST /api/v1/auth/refresh");
                attach_refresh_cookie(response, next_refresh);
                callback(response);
            } catch (const std::exception&) {
                auto response = error_response("server_error", "Unable to refresh session.", 500,
                                               rid, "POST /api/v1/auth/refresh");
                expire_refresh_cookie(response);
                callback(response);
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/auth/logout",
        [&config, database](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            const auto authenticated = principal(request, config);
            if (!authenticated) {
                callback(error_response("unauthorized", "A valid access token is required.", 401,
                                        rid, "POST /api/v1/auth/logout"));
                return;
            }
            try {
                const auto refresh = request->getCookie("refresh_token");
                if (!refresh.empty()) {
                    database->execSqlSync(
                        "UPDATE refresh_tokens SET revoked_at=NOW() "
                        "WHERE family_id=(SELECT family_id FROM refresh_tokens "
                        "WHERE token_hash=$1 AND user_id=$2::uuid) "
                        "AND user_id=$2::uuid AND revoked_at IS NULL",
                        stegovault::auth::sha256_hex(refresh), authenticated->user_id);
                }
                Json::Value body(Json::objectValue);
                body["status"] = "logged_out";
                auto response = json_response(std::move(body), 200, rid, "POST /api/v1/auth/logout");
                expire_refresh_cookie(response);
                callback(response);
            } catch (const std::exception&) {
                callback(error_response("server_error", "Unable to log out.", 500, rid,
                                        "POST /api/v1/auth/logout"));
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/me",
        [&config, database](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            const auto user = principal(request, config);
            if (!user) {
                callback(error_response("unauthorized", "A valid access token is required.", 401,
                                        rid, "GET /api/v1/me"));
                return;
            }
            try {
                const auto row = database->execSqlSync(
                    "SELECT id::text AS id, email, role FROM users "
                    "WHERE id=$1::uuid AND disabled_at IS NULL",
                    user->user_id);
                if (row.empty()) {
                    callback(error_response("unauthorized", "A valid access token is required.",
                                            401, rid, "GET /api/v1/me"));
                    return;
                }
                Json::Value body(Json::objectValue);
                body["id"] = row[0]["id"].as<std::string>();
                body["email"] = row[0]["email"].as<std::string>();
                body["role"] = row[0]["role"].as<std::string>();
                callback(json_response(std::move(body), 200, rid, "GET /api/v1/me"));
            } catch (const std::exception&) {
                callback(error_response("server_error", "Unable to load account.", 500, rid,
                                        "GET /api/v1/me"));
            }
        },
        {drogon::Get});

    app.registerHandler(
        "/api/v1/capacity",
        [&config](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            if (!principal(request, config)) {
                callback(error_response("unauthorized", "A valid access token is required.", 401,
                                        rid, "POST /api/v1/capacity"));
                return;
            }
            drogon::MultiPartParser multipart;
            if (multipart.parse(request) != 0) {
                callback(error_response("invalid_upload", "Malformed multipart request.", 400,
                                        rid, "POST /api/v1/capacity"));
                return;
            }
            const auto image_file = upload(multipart, "image");
            if (!image_file || image_file->contents.empty()) {
                callback(error_response("invalid_upload", "An image upload is required.", 400, rid,
                                        "POST /api/v1/capacity"));
                return;
            }
            if (image_file->contents.size() > kMaxImageBytes) {
                callback(error_response("upload_too_large", "Image limit is 10 MB.", 413, rid,
                                        "POST /api/v1/capacity"));
                return;
            }
            if (!image_format(image_file->contents)) {
                callback(error_response("unsupported_image", "Only BMP and PNG images are supported.",
                                        400, rid, "POST /api/v1/capacity"));
                return;
            }
            try {
                RequestFiles files;
                const auto path = files.write("image.bin", image_file->contents);
                const auto image = stego::load_image(path);
                if (!image || image.value().pixel_count() > 10000000U) {
                    callback(error_response(
                        "invalid_image",
                        "Image data is invalid or exceeds the processing limit.", 400, rid,
                                            "POST /api/v1/capacity"));
                    return;
                }
                Json::Value body(Json::objectValue);
                body["width"] = image.value().width();
                body["height"] = image.value().height();
                constexpr std::array<std::uint8_t, 3U> supported_bits{1U, 2U, 4U};
                for (const std::uint8_t bits : supported_bits) {
                    body["capacity_bytes"][std::to_string(bits)] =
                        static_cast<Json::UInt64>(
                            stego::image_capacity_bytes(image.value(), bits));
                }
                callback(json_response(std::move(body), 200, rid, "POST /api/v1/capacity"));
            } catch (const std::exception&) {
                callback(error_response("invalid_image", "Image data could not be processed.", 400,
                                        rid, "POST /api/v1/capacity"));
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/encode",
        [&config](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            if (!principal(request, config)) {
                callback(error_response("unauthorized", "A valid access token is required.", 401,
                                        rid, "POST /api/v1/encode"));
                return;
            }
            drogon::MultiPartParser multipart;
            if (multipart.parse(request) != 0) {
                callback(error_response("invalid_upload", "Malformed multipart request.", 400,
                                        rid, "POST /api/v1/encode"));
                return;
            }
            const auto cover = upload(multipart, "cover");
            const auto secret = upload(multipart, "file");
            const auto password = form_value(multipart, "password");
            if (!cover || !secret || password.empty()) {
                callback(error_response("invalid_upload",
                                        "Cover image, secret file, and password are required.", 400,
                                        rid, "POST /api/v1/encode"));
                return;
            }
            if (cover->contents.empty() || cover->contents.size() > kMaxImageBytes ||
                secret->contents.size() > kMaxSecretBytes) {
                callback(error_response("upload_too_large",
                                        "Image limit is 10 MB and secret-file limit is 5 MB.", 413,
                                        rid, "POST /api/v1/encode"));
                return;
            }
            const auto format = image_format(cover->contents);
            if (!format) {
                callback(error_response("unsupported_image", "Only BMP and PNG images are supported.",
                                        400, rid, "POST /api/v1/encode"));
                return;
            }
            stego::PayloadOptions options;
            const auto placement = form_value(multipart, "placement");
            if (placement.empty() || placement == "seq") {
                options.placement = stego::Placement::sequential;
            } else if (placement == "rand") {
                options.placement = stego::Placement::randomized;
            } else if (placement == "adaptive") {
                options.placement = stego::Placement::adaptive;
            } else {
                callback(error_response("invalid_option", "Placement must be seq, rand, or adaptive.",
                                        400, rid, "POST /api/v1/encode"));
                return;
            }
            const auto bits = form_value(multipart, "bits");
            if (!bits.empty()) {
                unsigned int parsed = 0U;
                const auto result = std::from_chars(bits.data(), bits.data() + bits.size(), parsed);
                if (result.ec != std::errc{} || result.ptr != bits.data() + bits.size() ||
                    (parsed != 1U && parsed != 2U && parsed != 4U)) {
                    callback(error_response("invalid_option", "Bits must be 1, 2, or 4.", 400,
                                            rid, "POST /api/v1/encode"));
                    return;
                }
                options.bits_per_channel = static_cast<std::uint8_t>(parsed);
            }
            try {
                RequestFiles files;
                const auto path = files.write("cover.bin", cover->contents);
                const auto image = stego::load_image(path);
                if (!image || image.value().pixel_count() > 10000000U) {
                    callback(error_response("invalid_image",
                                            "Image is invalid or exceeds the processing limit.", 400,
                                            rid, "POST /api/v1/encode"));
                    return;
                }
                const auto encoded = stego::encode_image(
                    image.value(), file_name(secret->name),
                    std::span<const std::uint8_t>(
                        reinterpret_cast<const std::uint8_t*>(secret->contents.data()),
                        secret->contents.size()),
                    password, options);
                if (!encoded) {
                    callback(error_response("encode_failed", encoded.error().message, 400, rid,
                                            "POST /api/v1/encode"));
                    return;
                }
                const auto result = encoded.value().encode_to_bytes(*format);
                if (!result) {
                    callback(error_response("encode_failed", "Unable to encode stego image.", 500,
                                            rid, "POST /api/v1/encode"));
                    return;
                }
                std::string contents(reinterpret_cast<const char*>(result.value().data()),
                                     result.value().size());
                auto response = binary_response(
                    std::move(contents), rid, "POST /api/v1/encode",
                    *format == stego::ImageFormat::png ? "image/png" : "image/bmp");
                response->addHeader("Content-Disposition",
                                    std::string("attachment; filename=\"stegovault.") +
                                        (*format == stego::ImageFormat::png ? "png" : "bmp") + "\"");
                callback(response);
            } catch (const std::exception&) {
                callback(error_response("encode_failed", "Unable to process the supplied files.", 400,
                                        rid, "POST /api/v1/encode"));
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/decode",
        [&config](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            if (!principal(request, config)) {
                callback(error_response("unauthorized", "A valid access token is required.", 401,
                                        rid, "POST /api/v1/decode"));
                return;
            }
            drogon::MultiPartParser multipart;
            if (multipart.parse(request) != 0) {
                callback(error_response("invalid_upload", "Malformed multipart request.", 400,
                                        rid, "POST /api/v1/decode"));
                return;
            }
            const auto stego_file = upload(multipart, "image");
            const auto password = form_value(multipart, "password");
            if (!stego_file || password.empty()) {
                callback(error_response("invalid_upload", "Image and password are required.", 400,
                                        rid, "POST /api/v1/decode"));
                return;
            }
            if (stego_file->contents.empty() || stego_file->contents.size() > kMaxImageBytes) {
                callback(error_response("upload_too_large", "Image limit is 10 MB.", 413, rid,
                                        "POST /api/v1/decode"));
                return;
            }
            if (!image_format(stego_file->contents)) {
                callback(error_response("unsupported_image", "Only BMP and PNG images are supported.",
                                        400, rid, "POST /api/v1/decode"));
                return;
            }
            try {
                RequestFiles files;
                const auto path = files.write("stego.bin", stego_file->contents);
                const auto image = stego::load_image(path);
                if (!image || image.value().pixel_count() > 10000000U) {
                    callback(error_response("invalid_image",
                                            "Image is invalid or exceeds the processing limit.", 400,
                                            rid, "POST /api/v1/decode"));
                    return;
                }
                const auto extracted = stego::decode_image(image.value(), password);
                if (!extracted) {
                    callback(error_response("decode_failed", extracted.error().message, 400, rid,
                                            "POST /api/v1/decode"));
                    return;
                }
                auto response = binary_response(
                    std::string(reinterpret_cast<const char*>(extracted.value().contents.data()),
                                extracted.value().contents.size()),
                    rid, "POST /api/v1/decode");
                response->addHeader("Content-Disposition",
                                    "attachment; filename=\"" +
                                        file_name(extracted.value().filename) + "\"");
                callback(response);
            } catch (const std::exception&) {
                callback(error_response("decode_failed", "Unable to decode the supplied image.", 400,
                                        rid, "POST /api/v1/decode"));
            }
        },
        {drogon::Post});

    app.registerHandler(
        "/api/v1/quality",
        [&config](const RequestPtr& request, Callback&& callback) {
            const auto rid = request_id();
            if (!principal(request, config)) {
                callback(error_response("unauthorized", "A valid access token is required.", 401,
                                        rid, "POST /api/v1/quality"));
                return;
            }
            drogon::MultiPartParser multipart;
            if (multipart.parse(request) != 0) {
                callback(error_response("invalid_upload", "Malformed multipart request.", 400,
                                        rid, "POST /api/v1/quality"));
                return;
            }
            const auto original_upload = upload(multipart, "original");
            const auto compared_upload = upload(multipart, "compared");
            if (!original_upload || !compared_upload) {
                callback(error_response("invalid_upload",
                                        "Original and compared images are required.", 400, rid,
                                        "POST /api/v1/quality"));
                return;
            }
            if (original_upload->contents.size() > kMaxImageBytes ||
                compared_upload->contents.size() > kMaxImageBytes) {
                callback(error_response("upload_too_large", "Image limit is 10 MB.", 413, rid,
                                        "POST /api/v1/quality"));
                return;
            }
            try {
                RequestFiles files;
                const auto original = stego::load_image(
                    files.write("original.bin", original_upload->contents));
                const auto compared = stego::load_image(
                    files.write("compared.bin", compared_upload->contents));
                if (!original || !compared ||
                    original.value().pixel_count() > 10000000U ||
                    compared.value().pixel_count() > 10000000U) {
                    callback(error_response("invalid_image",
                                            "Images are invalid or exceed the processing limit.",
                                            400, rid, "POST /api/v1/quality"));
                    return;
                }
                const auto quality_psnr = stego::psnr(original.value(), compared.value());
                const auto quality_ssim = stego::ssim(original.value(), compared.value());
                const auto difference = stego::diff_map(original.value(), compared.value());
                if (!quality_psnr || !quality_ssim || !difference) {
                    callback(error_response("quality_failed",
                                            "Images must have matching dimensions.", 400, rid,
                                            "POST /api/v1/quality"));
                    return;
                }
                auto heatmap = difference.value();
                for (auto& pixel : heatmap) {
                    pixel = pixel == 0U ? 0U : 255U;
                }
                const stego::Image diff_image(original.value().width(),
                                              original.value().height(), std::move(heatmap));
                const auto png = diff_image.encode_to_bytes(stego::ImageFormat::png);
                if (!png) {
                    callback(error_response("quality_failed", "Unable to encode difference map.",
                                            500, rid, "POST /api/v1/quality"));
                    return;
                }
                Json::Value body(Json::objectValue);
                body["psnr"] = quality_psnr.value();
                body["ssim"] = quality_ssim.value();
                body["diff_png_base64"] = base64_encode(png.value());
                callback(json_response(std::move(body), 200, rid, "POST /api/v1/quality"));
            } catch (const std::exception&) {
                callback(error_response("quality_failed", "Unable to process supplied images.", 400,
                                        rid, "POST /api/v1/quality"));
            }
        },
        {drogon::Post});
}

} // namespace

int main() {
    try {
        if (sodium_init() < 0) {
            throw std::runtime_error("libsodium initialization failed");
        }
        auto config = load_config();
        auto& app = drogon::app();
        app.setClientMaxBodySize(kMaxRequestBytes);
        app.createDbClient("postgresql", config.database_host, config.database_port,
                           config.database_name, config.database_user,
                           config.database_password, 4U, "", "default", false, "", 5.0);
        const auto database = app.getDbClient("default");
        run_migrations(database);
        register_routes(config, database);
        app.addListener("0.0.0.0", config.http_port).run();
    } catch (const std::exception& error) {
        Json::Value event(Json::objectValue);
        event["event"] = "startup_failed";
        event["message"] = error.what();
        Json::StreamWriterBuilder builder;
        builder["indentation"] = "";
        std::cerr << Json::writeString(builder, event) << '\n';
        return 1;
    }
    return 0;
}
