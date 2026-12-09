#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"

#include <pqxx/pqxx>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// 게임 서버가 쓰는 계정 DB 작업. 모두 DB 스레드에서 트랜잭션 안에서 부름
// 로그인(게스트, 구글), 로그인 토큰, 계정 연동, 입장권 발급은 로그인 API 서버(login-api/, TypeScript)가 맡음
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

    // 로그인 API 서버가 준 입장권을 쓰고 지움. 기한 안이면 그 계정의 마지막 로그인 시각을 갱신하고 돌려줌
    std::optional<Account> redeemTicket(pqxx::work &work, std::string_view ticket);

    enum class NicknameOutcome
    {
        Set,
        Taken,
        AlreadySet,
    };

    NicknameOutcome setNickname(pqxx::work &work, UserId userId, std::string_view nickname);

    // DB에 저장하는 입장권의 해시(SHA-256, 16진수). 로그인 API 서버의 hashToken과 같음
    std::string hashToken(std::string_view token);
} // namespace metaverse::accounts
