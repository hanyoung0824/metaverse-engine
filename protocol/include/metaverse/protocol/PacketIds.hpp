#pragma once

// 엔진 패킷 번호와 프로토콜 버전. 패킷 정의는 기능별 파일(LoginPackets.hpp, WorldPackets.hpp)
// 콘텐츠(카트리지) 패킷은 firstContentPacketId부터 번호를 붙임

#include "realtimenet/packet/Packet.hpp"

#include <cstdint>

namespace metaverse
{
    // 엔진이 쓰는 패킷 id. 콘텐츠 패킷은 firstContentPacketId부터 사용
    enum class EnginePacketId : std::uint16_t
    {
        C2S_TicketLogin = realtimenet::firstAppPacketId,
        S2C_LoginResult,
        C2S_SetNickname,
        S2C_SetNicknameResult,

        // 월드(위치 동기화). WorldPackets.hpp
        C2S_Move,
        S2C_MoveRejected,
        S2C_WorldEntered,
        S2C_WorldSnapshot,
        S2C_PlayerJoined,
        S2C_PlayerLeft,
    };

    constexpr std::uint16_t firstContentPacketId = 64;

    // 엔진 패킷 형식이나 의미를 바꾸면 올림
    constexpr std::uint8_t engineProtocolVersion = 7;

    // realtime-net에 넘기는 프로토콜 버전. 상위 바이트가 엔진, 하위 바이트가 콘텐츠
    // 둘 중 하나라도 서버와 클라이언트가 다르면 서버가 접속 직후 끊음
    constexpr std::uint16_t makeProtocolVersion(std::uint8_t contentProtocolVersion)
    {
        return static_cast<std::uint16_t>(engineProtocolVersion << 8 | contentProtocolVersion);
    }
} // namespace metaverse
