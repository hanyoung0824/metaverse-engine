#include "Ticket.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <utility>

namespace metaverse::tickets
{
    namespace
    {
        constexpr std::uint8_t version = 1;
        constexpr std::size_t headerSize = 35;
        constexpr std::size_t keySize = 32;
        constexpr std::size_t signatureSize = 64;

        struct PkeyDeleter
        {
            void operator()(EVP_PKEY *key) const
            {
                EVP_PKEY_free(key);
            }
        };

        struct MdCtxDeleter
        {
            void operator()(EVP_MD_CTX *ctx) const
            {
                EVP_MD_CTX_free(ctx);
            }
        };

        using Pkey = std::unique_ptr<EVP_PKEY, PkeyDeleter>;
        using MdCtx = std::unique_ptr<EVP_MD_CTX, MdCtxDeleter>;

        std::uint64_t readBigEndian(const std::uint8_t *data)
        {
            std::uint64_t value = 0;

            for (int i = 0; i < 8; ++i)
            {
                value = value << 8 | data[i];
            }

            return value;
        }

        void writeBigEndian(std::vector<std::uint8_t> &out, std::uint64_t value)
        {
            for (int shift = 56; shift >= 0; shift -= 8)
            {
                out.push_back(static_cast<std::uint8_t>(value >> shift));
            }
        }

        int base64Value(char c)
        {
            if (c >= 'A' && c <= 'Z')
            {
                return c - 'A';
            }

            if (c >= 'a' && c <= 'z')
            {
                return c - 'a' + 26;
            }

            if (c >= '0' && c <= '9')
            {
                return c - '0' + 52;
            }

            if (c == '-')
            {
                return 62;
            }

            return c == '_' ? 63 : -1;
        }

        bool verifySignature(EVP_PKEY *key, const std::uint8_t *message, std::size_t size,
                             const std::uint8_t *signature)
        {
            MdCtx ctx(EVP_MD_CTX_new());
            return ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key) == 1 &&
                   EVP_DigestVerify(ctx.get(), signature, signatureSize, message, size) == 1;
        }
    } // namespace

    std::string Ticket::nonceHex() const
    {
        constexpr char hex[] = "0123456789abcdef";
        std::string text;

        for (const std::uint8_t byte : nonce)
        {
            text.push_back(hex[byte >> 4]);
            text.push_back(hex[byte & 0x0F]);
        }

        return text;
    }

    bool isValidService(std::string_view name)
    {
        if (name.empty() || name.size() > 64 || name.front() == '-')
        {
            return false;
        }

        for (const char c : name)
        {
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            {
                return false;
            }
        }

        return true;
    }

    std::optional<std::vector<std::uint8_t>> decodeBase64Url(std::string_view text)
    {
        // 패딩 없는 base64에서 남는 글자가 1개인 길이는 없음
        if (text.size() % 4 == 1)
        {
            return std::nullopt;
        }

        std::vector<std::uint8_t> out;
        out.reserve(text.size() * 3 / 4);
        std::uint32_t buffer = 0;
        int bits = 0;

        for (const char c : text)
        {
            const int value = base64Value(c);

            if (value < 0)
            {
                return std::nullopt;
            }

            buffer = buffer << 6 | static_cast<std::uint32_t>(value);
            bits += 6;

            if (bits >= 8)
            {
                bits -= 8;
                out.push_back(static_cast<std::uint8_t>(buffer >> bits));
            }
        }

        // 남은 비트는 0이어야 함 (같은 바이트를 여러 글자로 쓰지 못하게)
        if ((buffer & ((1u << bits) - 1)) != 0)
        {
            return std::nullopt;
        }

        return out;
    }

    std::string encodeBase64Url(const std::uint8_t *data, std::size_t size)
    {
        constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string text;
        std::uint32_t buffer = 0;
        int bits = 0;

        for (std::size_t i = 0; i < size; ++i)
        {
            buffer = buffer << 8 | data[i];
            bits += 8;

            while (bits >= 6)
            {
                bits -= 6;
                text.push_back(alphabet[(buffer >> bits) & 0x3F]);
            }
        }

        if (bits > 0)
        {
            text.push_back(alphabet[(buffer << (6 - bits)) & 0x3F]);
        }

        return text;
    }

    struct Verifier::Keys
    {
        std::vector<Pkey> keys;
    };

    Verifier::Verifier() : m_keys(std::make_unique<Keys>()) {}

    Verifier::~Verifier() = default;
    Verifier::Verifier(Verifier &&) noexcept = default;
    Verifier &Verifier::operator=(Verifier &&) noexcept = default;

    bool Verifier::addPublicKey(std::string_view base64Url)
    {
        const auto raw = decodeBase64Url(base64Url);

        if (!raw || raw->size() != keySize)
        {
            return false;
        }

        Pkey key(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, raw->data(), raw->size()));

        if (!key)
        {
            return false;
        }

        m_keys->keys.push_back(std::move(key));
        return true;
    }

    bool Verifier::hasKeys() const
    {
        return !m_keys->keys.empty();
    }

    Check Verifier::verify(std::string_view text, std::string_view service, std::int64_t now, Ticket &ticket) const
    {
        const auto data = decodeBase64Url(text);

        if (!data || data->size() < headerSize + signatureSize || (*data)[0] != version)
        {
            return Check::Malformed;
        }

        const std::size_t serviceSize = (*data)[34];
        const std::size_t signedSize = headerSize + serviceSize;

        if (serviceSize == 0 || data->size() != signedSize + signatureSize)
        {
            return Check::Malformed;
        }

        bool signedByKnownKey = false;

        for (const Pkey &key : m_keys->keys)
        {
            if (verifySignature(key.get(), data->data(), signedSize, data->data() + signedSize))
            {
                signedByKnownKey = true;
                break;
            }
        }

        if (!signedByKnownKey)
        {
            return Check::BadSignature;
        }

        const std::string_view ticketService(reinterpret_cast<const char *>(data->data() + headerSize), serviceSize);

        if (ticketService != service)
        {
            return Check::WrongService;
        }

        const auto expiresAt = static_cast<std::int64_t>(readBigEndian(data->data() + 10));

        if (now > expiresAt + clockSkewSeconds || expiresAt > now + maxLifetimeSeconds + clockSkewSeconds)
        {
            return Check::Expired;
        }

        ticket.provider = static_cast<AuthProvider>((*data)[1]);
        ticket.userId = readBigEndian(data->data() + 2);
        ticket.expiresAt = expiresAt;
        std::copy(data->begin() + 18, data->begin() + 34, ticket.nonce.begin());
        ticket.service = ticketService;
        return Check::Ok;
    }

    std::optional<std::string> publicKeyOf(std::string_view signingKey)
    {
        const auto seed = decodeBase64Url(signingKey);

        if (!seed || seed->size() != keySize)
        {
            return std::nullopt;
        }

        Pkey key(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed->data(), seed->size()));
        std::uint8_t raw[keySize];
        std::size_t rawSize = keySize;

        if (!key || EVP_PKEY_get_raw_public_key(key.get(), raw, &rawSize) != 1 || rawSize != keySize)
        {
            return std::nullopt;
        }

        return encodeBase64Url(raw, rawSize);
    }

    std::optional<std::string> sign(std::string_view signingKey, const Ticket &ticket)
    {
        const auto seed = decodeBase64Url(signingKey);

        if (!seed || seed->size() != keySize || !isValidService(ticket.service) ||
            static_cast<std::uint16_t>(ticket.provider) > 0xFF)
        {
            return std::nullopt;
        }

        Pkey key(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed->data(), seed->size()));

        if (!key)
        {
            return std::nullopt;
        }

        std::vector<std::uint8_t> data{version, static_cast<std::uint8_t>(ticket.provider)};
        writeBigEndian(data, ticket.userId);
        writeBigEndian(data, static_cast<std::uint64_t>(ticket.expiresAt));
        data.insert(data.end(), ticket.nonce.begin(), ticket.nonce.end());
        data.push_back(static_cast<std::uint8_t>(ticket.service.size()));
        data.insert(data.end(), ticket.service.begin(), ticket.service.end());

        MdCtx ctx(EVP_MD_CTX_new());
        std::size_t signatureLength = signatureSize;
        std::vector<std::uint8_t> signature(signatureSize);

        if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1 ||
            EVP_DigestSign(ctx.get(), signature.data(), &signatureLength, data.data(), data.size()) != 1)
        {
            return std::nullopt;
        }

        data.insert(data.end(), signature.begin(), signature.end());
        return encodeBase64Url(data.data(), data.size());
    }
} // namespace metaverse::tickets
