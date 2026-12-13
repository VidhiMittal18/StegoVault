#include "util/auth.hpp"

#include <gtest/gtest.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

struct TestKeys {
    std::string private_key;
    std::string public_key;
};

TestKeys make_keys() {
    using Context = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
    using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
    using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;

    Context context(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_keygen_init(context.get()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_keygen_bits(context.get(), 2048) <= 0) {
        throw std::runtime_error("RSA test key setup failed");
    }
    EVP_PKEY* generated = nullptr;
    if (EVP_PKEY_keygen(context.get(), &generated) <= 0) {
        throw std::runtime_error("RSA test key generation failed");
    }
    Key key(generated, EVP_PKEY_free);

    Bio private_bio(BIO_new(BIO_s_mem()), BIO_free);
    Bio public_bio(BIO_new(BIO_s_mem()), BIO_free);
    if (!private_bio || !public_bio ||
        PEM_write_bio_PrivateKey(private_bio.get(), key.get(), nullptr, nullptr, 0, nullptr,
                                 nullptr) != 1 ||
        PEM_write_bio_PUBKEY(public_bio.get(), key.get()) != 1) {
        throw std::runtime_error("RSA test key serialization failed");
    }
    char* private_data = nullptr;
    char* public_data = nullptr;
    const auto private_size = BIO_get_mem_data(private_bio.get(), &private_data);
    const auto public_size = BIO_get_mem_data(public_bio.get(), &public_data);
    return {std::string(private_data, static_cast<std::size_t>(private_size)),
            std::string(public_data, static_cast<std::size_t>(public_size))};
}

TEST(AuthTests, ValidatesEmailAndPasswordPolicy) {
    EXPECT_TRUE(stegovault::auth::valid_email("person@example.org"));
    EXPECT_FALSE(stegovault::auth::valid_email("person@example"));
    EXPECT_FALSE(stegovault::auth::valid_email("person@@example.org"));
    EXPECT_FALSE(stegovault::auth::valid_email("person @example.org"));
    EXPECT_TRUE(stegovault::auth::valid_password("long-random-passphrase"));
    EXPECT_FALSE(stegovault::auth::valid_password("short"));
    EXPECT_FALSE(stegovault::auth::valid_password("Password123"));
}

TEST(AuthTests, HashesPasswordsWithArgon2idAndChecksThem) {
    const std::string password = "Correct-Horse-Battery-42!";
    const auto hash = stegovault::auth::hash_password(password);
    EXPECT_NE(hash.find("$argon2id$"), std::string::npos);
    EXPECT_TRUE(stegovault::auth::verify_password(password, hash));
    EXPECT_FALSE(stegovault::auth::verify_password("another-password", hash));
}

TEST(AuthTests, SignsAndVerifiesOnlyExpectedRs256Tokens) {
    const auto keys = make_keys();
    stegovault::auth::TokenSettings settings;
    settings.issuer = "stegovault-test";
    settings.audience = "api-test";
    settings.key_id = "test-key";
    settings.private_key_pem = keys.private_key;
    settings.public_key_pem = keys.public_key;
    settings.lifetime = std::chrono::seconds(30);

    const auto token = stegovault::auth::issue_access_token(
        settings, "2a2a3b3b-4c4c-4d4d-8e8e-123456789012", "user", "test-jti");
    const auto principal = stegovault::auth::verify_access_token(settings, token);
    ASSERT_TRUE(principal);
    EXPECT_EQ(principal->user_id, "2a2a3b3b-4c4c-4d4d-8e8e-123456789012");
    EXPECT_EQ(principal->role, "user");

    auto tampered = token;
    const auto signature_start = tampered.rfind('.') + 1U;
    tampered[signature_start] = tampered[signature_start] == 'A' ? 'B' : 'A';
    EXPECT_FALSE(stegovault::auth::verify_access_token(settings, tampered));

    auto wrong_issuer = settings;
    wrong_issuer.issuer = "another-service";
    EXPECT_FALSE(stegovault::auth::verify_access_token(wrong_issuer, token));
    EXPECT_FALSE(stegovault::auth::verify_access_token(settings, "not.a.jwt"));
}

TEST(AuthTests, RejectsExpiredAccessTokens) {
    const auto keys = make_keys();
    stegovault::auth::TokenSettings settings;
    settings.issuer = "stegovault-test";
    settings.audience = "api-test";
    settings.key_id = "test-key";
    settings.private_key_pem = keys.private_key;
    settings.public_key_pem = keys.public_key;
    settings.lifetime = std::chrono::seconds(1);
    const auto token = stegovault::auth::issue_access_token(
        settings, "2a2a3b3b-4c4c-4d4d-8e8e-123456789012", "user", "expired-jti");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    EXPECT_FALSE(stegovault::auth::verify_access_token(settings, token));
}

TEST(AuthTests, CreatesUnpaddedOpaqueRefreshTokens) {
    const auto token = stegovault::auth::random_token(32U);
    ASSERT_EQ(token.size(), 43U);
    EXPECT_EQ(token.find('='), std::string::npos);
    EXPECT_EQ(stegovault::auth::sha256_hex(token).size(), 64U);
    EXPECT_NE(token, stegovault::auth::random_token(32U));
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
