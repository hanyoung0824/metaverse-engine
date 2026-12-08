#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"

#include <pqxx/pqxx>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// 계정 테이블(database/schema.sql의 accounts)을 다루는 DB 작업. 모두 DB 스레드에서 트랜잭션 안에서 부름
// 계정 하나에 로그인 수단 하나: (provider, subject)
//   게스트: (Guest, 게스트 토큰의 SHA-256). 토큰 자체는 저장하지 않으므로 DB가 새어도 게스트로 들어올 수 없음
//   구글: (Google, 구글 sub)
namespace metaverse::accounts
{
    // auth_providers 테이블의 번호와 같아야 함
    enum class Provider : std::int16_t
    {
        Guest = 0,
        Google = 1,
    };

    struct Account
    {
        UserId userId = 0;
        // 아직 정하지 않았으면 빈 문자열
        std::string nickname;
    };

    // 찾으면 마지막 로그인 시각도 갱신함
    std::optional<Account> login(pqxx::work &work, Provider provider, std::string_view subject);

    // 새 계정을 만듦
    Account create(pqxx::work &work, Provider provider, std::string_view subject);

    enum class ConvertOutcome
    {
        Converted,
        NotGuest, // 게스트 계정이 아님 (이미 다른 수단으로 로그인하는 계정)
        InUse,    // 그 (provider, subject)는 다른 계정이 씀
    };

    // 게스트 계정의 로그인 수단을 바꿈. 그 뒤로 게스트 토큰으로는 들어올 수 없음
    ConvertOutcome convertGuest(pqxx::work &work, UserId userId, Provider provider, std::string_view subject);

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
