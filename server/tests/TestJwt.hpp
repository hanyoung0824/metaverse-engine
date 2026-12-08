#pragma once

// 테스트용 RSA 키로 구글 ID 토큰 모양의 JWT를 만듦

#include <nlohmann/json.hpp>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>

#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace testjwt
{
    inline std::string base64Url(const unsigned char *data, std::size_t size)
    {
        constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string out;
        std::uint32_t buffer = 0;
        int bits = 0;

        for (std::size_t i = 0; i < size; ++i)
        {
            buffer = buffer << 8 | data[i];
            bits += 8;

            while (bits >= 6)
            {
                bits -= 6;
                out.push_back(alphabet[buffer >> bits & 0x3F]);
            }
        }

        if (bits > 0)
        {
            out.push_back(alphabet[buffer << (6 - bits) & 0x3F]);
        }

        return out;
    }

    inline std::string base64Url(std::string_view text)
    {
        return base64Url(reinterpret_cast<const unsigned char *>(text.data()), text.size());
    }

    class Signer
    {
    public:
        explicit Signer(std::string kid) : m_kid(std::move(kid)), m_key(EVP_RSA_gen(2048))
        {
            if (!m_key)
            {
                throw std::runtime_error("EVP_RSA_gen failed");
            }
        }

        ~Signer()
        {
            EVP_PKEY_free(m_key);
        }

        Signer(const Signer &) = delete;
        Signer &operator=(const Signer &) = delete;

        // {"keys": [{"kid", "kty", "alg", "n", "e"}]}
        nlohmann::json jwk() const
        {
            return {{"kid", m_kid},
                    {"kty", "RSA"},
                    {"alg", "RS256"},
                    {"use", "sig"},
                    {"n", bigNum(OSSL_PKEY_PARAM_RSA_N)},
                    {"e", bigNum(OSSL_PKEY_PARAM_RSA_E)}};
        }

        std::string sign(const nlohmann::json &payload, std::string_view alg = "RS256") const
        {
            const nlohmann::json header = {{"alg", alg}, {"kid", m_kid}, {"typ", "JWT"}};
            const std::string signedPart = base64Url(header.dump()) + '.' + base64Url(payload.dump());

            EVP_MD_CTX *context = EVP_MD_CTX_new();
            std::size_t length = 0;
            std::vector<unsigned char> signature;

            if (EVP_DigestSignInit(context, nullptr, EVP_sha256(), nullptr, m_key) == 1 &&
                EVP_DigestSign(context, nullptr, &length, reinterpret_cast<const unsigned char *>(signedPart.data()),
                               signedPart.size()) == 1)
            {
                signature.resize(length);
                EVP_DigestSign(context, signature.data(), &length,
                               reinterpret_cast<const unsigned char *>(signedPart.data()), signedPart.size());
                signature.resize(length);
            }

            EVP_MD_CTX_free(context);
            return signedPart + '.' + base64Url(signature.data(), signature.size());
        }

    private:
        std::string bigNum(const char *name) const
        {
            BIGNUM *value = nullptr;
            EVP_PKEY_get_bn_param(m_key, name, &value);
            std::vector<unsigned char> bytes(static_cast<std::size_t>(BN_num_bytes(value)));
            BN_bn2bin(value, bytes.data());
            BN_free(value);
            return base64Url(bytes.data(), bytes.size());
        }

    private:
        std::string m_kid;
        EVP_PKEY *m_key;
    };

    // 구글 ID 토큰의 페이로드. 지금부터 1시간 유효
    inline nlohmann::json googlePayload(const std::string &clientId, const std::string &subject)
    {
        const auto now =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        return {{"iss", "https://accounts.google.com"}, {"aud", clientId}, {"sub", subject},
                {"email", subject + "@example.com"},    {"iat", now},      {"exp", now + 3600}};
    }
} // namespace testjwt
