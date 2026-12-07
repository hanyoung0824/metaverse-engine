#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/packet/PacketReader.hpp"
#include "realtimenet/packet/PacketWriter.hpp"

#include <cstdint>
#include <string>
#include <utility>

// 엔진이 처리하는 패킷. 받은 값은 믿을 수 없으므로 validate()에서 값 규칙 검사 필수
namespace metaverse::c2s
{
    // 로그인 전에 보내는 패킷. 지금은 닉네임만으로 입장하며, 계정 로그인이 붙으면 토큰이 추가됨
    class Login : public realtimenet::Packet<EnginePacketId::C2S_Login>
    {
    public:
        Login() = default;
        explicit Login(std::string nickname) : nickname(std::move(nickname)) {}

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
        LoginResult(metaverse::LoginResult result, std::string nickname)
            : result(result), nickname(std::move(nickname))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;

            if (!reader.readUInt16(value))
            {
                return false;
            }

            result = static_cast<metaverse::LoginResult>(value);
            return reader.readString(nickname);
        }

        bool validate() const override
        {
            return result <= metaverse::LoginResult::AlreadyLoggedIn && nickname.size() <= maxNicknameBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
            writer.writeString(nickname);
        }

    public:
        metaverse::LoginResult result = metaverse::LoginResult::Ok;
        // 성공했을 때만 채움
        std::string nickname;
    };
} // namespace metaverse::s2c
