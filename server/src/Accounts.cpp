#include "Accounts.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <stdexcept>

namespace metaverse::accounts
{
    std::optional<Account> login(pqxx::work &work, Provider provider, std::string_view subject)
    {
        const pqxx::result rows =
            work.exec("UPDATE accounts SET last_login = now() WHERE provider = $1 AND subject = $2 "
                      "RETURNING account_id, coalesce(nickname, '')",
                      pqxx::params{static_cast<std::int16_t>(provider), subject});

        if (rows.empty())
        {
            return std::nullopt;
        }

        return Account{rows[0][0].as<UserId>(), provider, rows[0][1].as<std::string>()};
    }

    Account create(pqxx::work &work, Provider provider, std::string_view subject)
    {
        const auto userId = work.query_value<UserId>(
            "INSERT INTO accounts (provider, subject, last_login) VALUES ($1, $2, now()) RETURNING account_id",
            pqxx::params{static_cast<std::int16_t>(provider), subject});
        return Account{userId, provider, ""};
    }

    std::pair<Account, std::string> createGuest(pqxx::work &work)
    {
        std::string token = makeToken();
        const std::string hash = hashToken(token);
        const Account account = create(work, Provider::Guest, hash);
        work.exec("INSERT INTO login_tokens (token_hash, account_id) VALUES ($1, $2)",
                  pqxx::params{hash, account.userId});
        return {account, std::move(token)};
    }

    namespace
    {
        Account accountOf(const pqxx::row &row)
        {
            return Account{row[0].as<UserId>(), static_cast<Provider>(row[1].as<std::int16_t>()),
                           row[2].as<std::string>()};
        }
    } // namespace

    std::optional<Account> findByToken(pqxx::work &work, std::string_view token)
    {
        const pqxx::result rows =
            work.exec("WITH used AS (UPDATE login_tokens SET last_used = now() WHERE token_hash = $1 "
                      "RETURNING account_id) "
                      "SELECT accounts.account_id, provider, coalesce(nickname, '') FROM accounts JOIN used "
                      "ON accounts.account_id = used.account_id",
                      pqxx::params{hashToken(token)});

        return rows.empty() ? std::nullopt : std::optional(accountOf(rows[0]));
    }

    void revokeToken(pqxx::work &work, std::string_view token)
    {
        work.exec("DELETE FROM login_tokens WHERE token_hash = $1", pqxx::params{hashToken(token)});
    }

    std::string issueTicket(pqxx::work &work, UserId userId, std::chrono::seconds lifetime)
    {
        work.exec("DELETE FROM login_tickets WHERE expires_at < now()");
        std::string ticket = makeToken();
        work.exec("INSERT INTO login_tickets (ticket_hash, account_id, expires_at) "
                  "VALUES ($1, $2, now() + make_interval(secs => $3))",
                  pqxx::params{hashToken(ticket), userId, static_cast<double>(lifetime.count())});
        return ticket;
    }

    std::optional<Account> redeemTicket(pqxx::work &work, std::string_view ticket)
    {
        const pqxx::result rows =
            work.exec("WITH used AS (DELETE FROM login_tickets WHERE ticket_hash = $1 AND expires_at > now() "
                      "RETURNING account_id) "
                      "UPDATE accounts SET last_login = now() FROM used WHERE accounts.account_id = used.account_id "
                      "RETURNING accounts.account_id, provider, coalesce(nickname, '')",
                      pqxx::params{hashToken(ticket)});

        return rows.empty() ? std::nullopt : std::optional(accountOf(rows[0]));
    }

    std::string issueToken(pqxx::work &work, UserId userId)
    {
        std::string token = makeToken();
        work.exec("INSERT INTO login_tokens (token_hash, account_id) VALUES ($1, $2)",
                  pqxx::params{hashToken(token), userId});
        return token;
    }

    ConvertOutcome convertGuest(pqxx::work &work, UserId userId, Provider provider, std::string_view subject)
    {
        // 그 수단을 다른 계정이 쓰면 unique 위반이 트랜잭션 전체를 깨므로 세이브포인트 안에서 시도함
        try
        {
            pqxx::subtransaction attempt(work);
            const pqxx::result rows =
                attempt.exec("UPDATE accounts SET provider = $2, subject = $3 WHERE account_id = $1 AND provider = $4 "
                             "RETURNING account_id",
                             pqxx::params{userId, static_cast<std::int16_t>(provider), subject,
                                          static_cast<std::int16_t>(Provider::Guest)});
            attempt.commit();
            return rows.empty() ? ConvertOutcome::NotGuest : ConvertOutcome::Converted;
        }
        catch (const pqxx::unique_violation &)
        {
            return ConvertOutcome::InUse;
        }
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

    std::string makeToken()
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

    std::string hashToken(std::string_view token)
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
