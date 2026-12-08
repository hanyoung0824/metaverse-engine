#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"

#include <pqxx/pqxx>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// 계정 테이블(database/schema.sql의 accounts, login_tokens, login_tickets)을 다루는 DB 작업. 모두 DB 스레드에서
// 트랜잭션 안에서 부름 계정 하나에 로그인 수단 하나: (provider, subject)
//   게스트: (Guest, 처음 준 로그인 토큰의 SHA-256)
//   구글: (Google, 구글 sub)
// 로그인 토큰은 해시만 저장하므로 DB가 새어도 토큰으로 들어올 수 없음
namespace metaverse::accounts
{
    using Provider = AuthProvider;

    struct Account
    {
        UserId userId = 0;
        Provider provider = Provider::Guest;
        // 아직 정하지 않았으면 빈 문자열
        std::string nickname;
    };

    // 소셜 계정으로 로그인. 찾으면 마지막 로그인 시각도 갱신함
    std::optional<Account> login(pqxx::work &work, Provider provider, std::string_view subject);

    // 소셜 계정을 새로 만듦
    Account create(pqxx::work &work, Provider provider, std::string_view subject);

    // 새 게스트 계정을 만들고 그 계정의 로그인 토큰을 돌려줌
    std::pair<Account, std::string> createGuest(pqxx::work &work);

    // 로그인 토큰의 계정. 찾으면 토큰의 마지막 사용 시각을 갱신함
    std::optional<Account> findByToken(pqxx::work &work, std::string_view token);

    // 이 계정의 로그인 토큰을 새로 만들어 돌려줌
    std::string issueToken(pqxx::work &work, UserId userId);

    // 로그인 토큰을 지움(로그아웃). 없으면 아무 일도 없음
    void revokeToken(pqxx::work &work, std::string_view token);

    // 이 계정의 게임 서버 입장권을 새로 만들어 돌려줌. 기한이 지난 입장권은 이때 지움
    std::string issueTicket(pqxx::work &work, UserId userId, std::chrono::seconds lifetime);

    // 입장권을 쓰고 지움. 기한 안이면 그 계정의 마지막 로그인 시각을 갱신하고 돌려줌
    std::optional<Account> redeemTicket(pqxx::work &work, std::string_view ticket);

    enum class ConvertOutcome
    {
        Converted,
        NotGuest, // 게스트 계정이 아님 (이미 다른 수단으로 로그인하는 계정)
        InUse,    // 그 (provider, subject)는 다른 계정이 씀
    };

    // 게스트 계정의 로그인 수단을 바꿈. 이미 준 로그인 토큰은 그대로 쓸 수 있음
    ConvertOutcome convertGuest(pqxx::work &work, UserId userId, Provider provider, std::string_view subject);

    enum class NicknameOutcome
    {
        Set,
        Taken,
        AlreadySet,
    };

    NicknameOutcome setNickname(pqxx::work &work, UserId userId, std::string_view nickname);

    // 새 로그인 토큰, 입장권(무작위 32바이트, base64url)
    std::string makeToken();

    // DB에 저장하는 로그인 토큰, 입장권의 해시(SHA-256, 16진수)
    std::string hashToken(std::string_view token);
} // namespace metaverse::accounts
