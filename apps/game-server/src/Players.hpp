#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"

#include <pqxx/pqxx>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// 서비스 DB(database/service.sql)의 엔진 테이블 작업. 모두 DB 스레드에서 트랜잭션 안에서 부름
// 계정(로그인, 연동)은 공용 계정 DB와 로그인 API 서버(apps/login-api)가 맡고, 게임 서버는 서명한 입장권(Ticket.hpp)만 받음
namespace metaverse::players
{
    // 확인한 입장권을 씀. nonce를 used_tickets에 남겨 다시 쓰지 못하게 하고, 이 서비스의 플레이어 행을 만들거나 갱신함
    // 이미 쓴 입장권이면 nullopt. 아니면 이 서비스의 닉네임(아직 정하지 않았으면 빈 문자열)
    // expiresAt은 유닉스 초. 만료 시각이 지나고 조금 뒤 nonce를 지움
    std::optional<std::string> redeemTicket(pqxx::work &work, UserId userId, std::string_view nonce,
                                            std::int64_t expiresAt);

    enum class NicknameOutcome
    {
        Set,
        Taken,
        AlreadySet,
    };

    NicknameOutcome setNickname(pqxx::work &work, UserId userId, std::string_view nickname);
} // namespace metaverse::players
