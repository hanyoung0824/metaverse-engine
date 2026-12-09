#include "Accounts.hpp"

#include <openssl/evp.h>

#include <array>
#include <stdexcept>

namespace metaverse::accounts
{
    namespace
    {
        Account accountOf(const pqxx::row &row)
        {
            return Account{row[0].as<UserId>(), static_cast<Provider>(row[1].as<std::int16_t>()),
                           row[2].as<std::string>()};
        }
    } // namespace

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
