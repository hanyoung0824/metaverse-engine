#include "Accounts.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <stdexcept>

namespace metaverse::accounts
{
    std::optional<Account> login(pqxx::work &work, std::string_view provider, std::string_view subject)
    {
        const pqxx::result rows =
            work.exec("UPDATE accounts SET last_login = now() FROM auth_identities i "
                      "WHERE i.provider = $1 AND i.subject = $2 AND accounts.account_id = i.account_id "
                      "RETURNING accounts.account_id, coalesce(accounts.nickname, '')",
                      pqxx::params{provider, subject});

        if (rows.empty())
        {
            return std::nullopt;
        }

        return Account{rows[0][0].as<UserId>(), rows[0][1].as<std::string>()};
    }

    Account create(pqxx::work &work, std::string_view provider, std::string_view subject)
    {
        const auto userId =
            work.query_value<UserId>("INSERT INTO accounts (last_login) VALUES (now()) RETURNING account_id");
        work.exec("INSERT INTO auth_identities (provider, subject, account_id) VALUES ($1, $2, $3)",
                  pqxx::params{provider, subject, userId});
        return Account{userId, ""};
    }

    LinkOutcome link(pqxx::work &work, UserId userId, std::string_view provider, std::string_view subject)
    {
        const pqxx::result existing = work.exec(
            "SELECT account_id FROM auth_identities WHERE provider = $1 AND (account_id = $2 OR subject = $3)",
            pqxx::params{provider, userId, subject});

        for (const pqxx::row &row : existing)
        {
            if (row[0].as<UserId>() == userId)
            {
                return LinkOutcome::AlreadyLinked;
            }
        }

        if (!existing.empty())
        {
            return LinkOutcome::InUse;
        }

        // 위 확인과 넣기 사이에 다른 연결이 같은 구글 계정을 넣으면 0행
        const pqxx::result inserted =
            work.exec("INSERT INTO auth_identities (provider, subject, account_id) VALUES ($1, $2, $3) "
                      "ON CONFLICT DO NOTHING RETURNING account_id",
                      pqxx::params{provider, subject, userId});
        return inserted.empty() ? LinkOutcome::InUse : LinkOutcome::Linked;
    }

    NicknameOutcome setNickname(pqxx::work &work, UserId userId, std::string_view nickname)
    {
        // 닉네임 중복(unique 위반)은 트랜잭션 전체를 깨므로 세이브포인트 안에서 시도함
        try
        {
            pqxx::subtransaction attempt(work);
            const pqxx::result rows =
                attempt.exec("UPDATE accounts SET nickname = $2 WHERE account_id = $1 AND nickname IS NULL "
                             "RETURNING account_id",
                             pqxx::params{userId, nickname});
            attempt.commit();
            return rows.empty() ? NicknameOutcome::AlreadySet : NicknameOutcome::Set;
        }
        catch (const pqxx::unique_violation &)
        {
            return NicknameOutcome::Taken;
        }
    }

    std::string makeGuestToken()
    {
        std::array<unsigned char, 32> bytes{};

        if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1)
        {
            throw std::runtime_error("RAND_bytes failed");
        }

        constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string token;
        std::uint32_t buffer = 0;
        int bits = 0;

        for (const unsigned char byte : bytes)
        {
            buffer = buffer << 8 | byte;
            bits += 8;

            while (bits >= 6)
            {
                bits -= 6;
                token.push_back(alphabet[buffer >> bits & 0x3F]);
            }
        }

        if (bits > 0)
        {
            token.push_back(alphabet[buffer << (6 - bits) & 0x3F]);
        }

        return token;
    }

    std::string hashGuestToken(std::string_view token)
    {
        std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
        unsigned int length = 0;

        if (EVP_Digest(token.data(), token.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1)
        {
            throw std::runtime_error("SHA-256 failed");
        }

        constexpr char hex[] = "0123456789abcdef";
        std::string text;

        for (unsigned int i = 0; i < length; ++i)
        {
            text.push_back(hex[digest[i] >> 4]);
            text.push_back(hex[digest[i] & 0x0F]);
        }

        return text;
    }
} // namespace metaverse::accounts
