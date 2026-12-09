#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/packet/PacketReader.hpp"
#include "realtimenet/packet/PacketWriter.hpp"

#include <cstdint>
#include <string>
#include <utility>

// 엔진이 처리하는 패킷. 받은 값은 믿을 수 없으므로 validate()에서 값 규칙 검사 필수
//
// 로그인 흐름
//   0. 로그인(게스트, 구글)과 계정 연동은 로그인 API 서버(HTTP)가 맡음. 클라이언트는 거기서 입장권을 받아 옴
//   1. TicketLogin(입장권) → LoginResult (userId, 로그인 방식, 닉네임)
//      같은 계정이 이미 접속해 있으면 AccountInUse. 사용자가 원하면 replaceExisting을 켜고 새 입장권으로 다시 보내
//      기존 세션을 끝내고(그쪽에는 Kicked) 들어감
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음
namespace metaverse::c2s
{
    // 로그인 API 서버에서 받은 입장권으로 로그인
    // replaceExisting이 켜져 있으면 같은 계정의 기존 세션을 끝내고 들어감
    class TicketLogin : public realtimenet::Packet<EnginePacketId::C2S_TicketLogin>
    {
    public:
        TicketLogin() = default;
        explicit TicketLogin(std::string ticket, bool replaceExisting = false)
            : ticket(std::move(ticket)), replaceExisting(replaceExisting)
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t replace = 0;

            if (!reader.readString(ticket) || !reader.readUInt16(replace) || replace > 1)
            {
                return false;
            }

            replaceExisting = replace == 1;
            return true;
        }

        bool validate() const override
        {
            return !ticket.empty() && ticket.size() <= maxTicketBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(ticket);
            writer.writeUInt16(replaceExisting ? 1 : 0);
        }

    public:
        std::string ticket;
        bool replaceExisting = false;
    };

    // 로그인한 뒤 닉네임이 없을 때 한 번 정함
    class SetNickname : public realtimenet::Packet<EnginePacketId::C2S_SetNickname>
    {
    public:
        SetNickname() = default;
        explicit SetNickname(std::string nickname) : nickname(std::move(nickname)) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readString(nickname);
        }

        // 너무 길면 조작된 패킷으로 보고 연결을 끊음. 닉네임 규칙은 결과 패킷으로 알림
        bool validate() const override
        {
            return nickname.size() <= maxNicknameBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(nickname);
        }

    public:
        std::string nickname;
    };
} // namespace metaverse::c2s

namespace metaverse::s2c
{
    class LoginResult : public realtimenet::Packet<EnginePacketId::S2C_LoginResult>
    {
    public:
        LoginResult() = default;
        explicit LoginResult(metaverse::LoginResult result) : result(result) {}
        LoginResult(UserId userId, AuthProvider provider, std::string nickname)
            : userId(userId), provider(provider), nickname(std::move(nickname))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;
            std::uint16_t providerValue = 0;

            if (!reader.readUInt16(value) || !reader.readUInt64(userId) || !reader.readUInt16(providerValue) ||
                !reader.readString(nickname))
            {
                return false;
            }

            result = static_cast<metaverse::LoginResult>(value);
            provider = static_cast<AuthProvider>(providerValue);
            return true;
        }

        bool validate() const override
        {
            return result <= metaverse::LoginResult::Unavailable && nickname.size() <= maxNicknameBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
            writer.writeUInt64(userId);
            writer.writeUInt16(static_cast<std::uint16_t>(provider));
            writer.writeString(nickname);
        }

    public:
        metaverse::LoginResult result = metaverse::LoginResult::Ok;
        // 아래는 성공했을 때만 채움
        UserId userId = 0;
        // 이 계정의 로그인 방식. 게스트면 계정 연동을 권할 수 있음
        AuthProvider provider = AuthProvider::Guest;
        // 정해 둔 닉네임. 비어 있으면 SetNickname으로 정해야 입장함
        std::string nickname;
    };

    class SetNicknameResult : public realtimenet::Packet<EnginePacketId::S2C_SetNicknameResult>
    {
    public:
        SetNicknameResult() = default;
        SetNicknameResult(metaverse::SetNicknameResult result, std::string nickname)
            : result(result), nickname(std::move(nickname))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;

            if (!reader.readUInt16(value) || !reader.readString(nickname))
            {
                return false;
            }

            result = static_cast<metaverse::SetNicknameResult>(value);
            return true;
        }

        bool validate() const override
        {
            return result <= metaverse::SetNicknameResult::Unavailable && nickname.size() <= maxNicknameBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
            writer.writeString(nickname);
        }

    public:
        metaverse::SetNicknameResult result = metaverse::SetNicknameResult::Ok;
        // 성공했을 때만 채움
        std::string nickname;
    };
} // namespace metaverse::s2c
