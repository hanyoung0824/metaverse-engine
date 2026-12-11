#include "Players.hpp"

#include "Ticket.hpp"

namespace metaverse::players
{
    std::optional<std::string> redeemTicket(pqxx::work &work, UserId userId, std::string_view nonce,
                                            std::int64_t expiresAt)
    {
        // 시계가 어긋난 만큼 더 받으므로(Ticket.hpp의 clockSkewSeconds) 그보다 넉넉히 남겨 둠
        work.exec("DELETE FROM used_tickets WHERE expires_at < now() - make_interval(secs => $1)",
                  pqxx::params{static_cast<double>(tickets::clockSkewSeconds * 10)});

        const pqxx::result used = work.exec("INSERT INTO used_tickets (nonce, expires_at) VALUES ($1, to_timestamp($2)) "
                                            "ON CONFLICT (nonce) DO NOTHING RETURNING nonce",
                                            pqxx::params{nonce, static_cast<double>(expiresAt)});

        if (used.empty())
        {
            return std::nullopt;
        }

        return work.query_value<std::string>(
            "INSERT INTO players (account_id, last_login) VALUES ($1, now()) "
            "ON CONFLICT (account_id) DO UPDATE SET last_login = now() "
            "RETURNING coalesce(nickname, '')",
            pqxx::params{static_cast<std::int64_t>(userId)});
    }

    NicknameOutcome setNickname(pqxx::work &work, UserId userId, std::string_view nickname)
    {
        // 닉네임 중복(unique 위반)은 트랜잭션 전체를 깨므로 세이브포인트 안에서 시도함
        try
        {
            pqxx::subtransaction attempt(work);
            const pqxx::result rows =
                attempt.exec("UPDATE players SET nickname = $2 WHERE account_id = $1 AND nickname IS NULL "
                             "RETURNING account_id",
                             pqxx::params{static_cast<std::int64_t>(userId), nickname});
            attempt.commit();
            return rows.empty() ? NicknameOutcome::AlreadySet : NicknameOutcome::Set;
        }
        catch (const pqxx::unique_violation &)
        {
            return NicknameOutcome::Taken;
        }
    }
} // namespace metaverse::players
