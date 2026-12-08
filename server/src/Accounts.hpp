#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"

#include <pqxx/pqxx>

#include <optional>
#include <string>
#include <string_view>

// 계정 테이블(database/schema.sql의 accounts, auth_identities)을 다루는 DB 작업. 모두 DB 스레드에서 트랜잭션 안에서
// 부름 로그인 수단은 auth_identities에 (provider, subject)로 둠
//   구글: ("google", 구글 sub)
//   게스트: ("guest", 게스트 토큰의 SHA-256). 토큰 자체는 저장하지 않으므로 DB가 새어도 게스트로 들어올 수 없음
namespace metaverse::accounts
{
    constexpr std::string_view googleProvider = "google";
    constexpr std::string_view guestProvider = "guest";

    struct Account
    {
        UserId userId = 0;
        // 아직 정하지 않았으면 빈 문자열
        std::string nickname;
    };

    // 찾으면 마지막 로그인 시각도 갱신함
    std::optional<Account> login(pqxx::work &work, std::string_view provider, std::string_view subject);

    // 새 계정과 로그인 수단을 함께 만듦
    Account create(pqxx::work &work, std::string_view provider, std::string_view subject);

    enum class LinkOutcome
    {
        Linked,
        AlreadyLinked, // 이 계정에 같은 provider가 이미 있음
        InUse,         // 그 (provider, subject)는 다른 계정에 있음
    };

    LinkOutcome link(pqxx::work &work, UserId userId, std::string_view provider, std::string_view subject);

    enum class NicknameOutcome
    {
        Set,
        Taken,
        AlreadySet,
    };

    NicknameOutcome setNickname(pqxx::work &work, UserId userId, std::string_view nickname);

    // 새 게스트 토큰(무작위 32바이트, base64url)
    std::string makeGuestToken();

    // DB에 저장하는 게스트 토큰의 해시(SHA-256, 16진수)
    std::string hashGuestToken(std::string_view token);
} // namespace metaverse::accounts
