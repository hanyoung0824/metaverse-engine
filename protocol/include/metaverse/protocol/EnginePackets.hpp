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
//   1. GuestLogin 또는 GoogleLogin → LoginResult (userId, 정해 둔 닉네임, 새 게스트면 게스트 토큰)
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음
//   로그인한 뒤 게스트라면 LinkGoogle로 구글 계정으로 바꿀 수 있음 (계정 하나에 로그인 수단 하나)
namespace metaverse::c2s
{
    // 게스트로 로그인. 처음이면 guestToken을 비워 보내고, 받은 토큰을 보관해 두었다가 다음에 보냄
    class GuestLogin : public realtimenet::Packet<EnginePacketId::C2S_GuestLogin>
    {
    public:
        GuestLogin() = default;
        explicit GuestLogin(std::string guestToken) : guestToken(std::move(guestToken)) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readString(guestToken);
        }

        bool validate() const override
        {
            return guestToken.size() <= maxGuestTokenBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(guestToken);
        }

    public:
        std::string guestToken;
    };

    // 구글 로그인으로 받은 ID 토큰(JWT)으로 로그인. 처음 보는 구글 계정이면 새 계정을 만듦
    class GoogleLogin : public realtimenet::Packet<EnginePacketId::C2S_GoogleLogin>
    {
    public:
        GoogleLogin() = default;
        explicit GoogleLogin(std::string idToken) : idToken(std::move(idToken)) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readString(idToken);
        }

        bool validate() const override
        {
            return !idToken.empty() && idToken.size() <= maxGoogleIdTokenBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(idToken);
        }

    public:
        std::string idToken;
    };

    // 게스트 계정을 구글 계정으로 바꿈. 그 뒤로는 구글 로그인으로 같은 계정에 들어오고, 게스트 토큰은 더 쓸 수 없음
    class LinkGoogle : public realtimenet::Packet<EnginePacketId::C2S_LinkGoogle>
    {
    public:
        LinkGoogle() = default;
        explicit LinkGoogle(std::string idToken) : idToken(std::move(idToken)) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readString(idToken);
        }

        bool validate() const override
        {
            return !idToken.empty() && idToken.size() <= maxGoogleIdTokenBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(idToken);
        }

    public:
        std::string idToken;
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
        LoginResult(UserId userId, std::string nickname, std::string guestToken)
            : userId(userId), nickname(std::move(nickname)), guestToken(std::move(guestToken))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;

            if (!reader.readUInt16(value) || !reader.readUInt64(userId) || !reader.readString(nickname) ||
                !reader.readString(guestToken))
            {
                return false;
            }

            result = static_cast<metaverse::LoginResult>(value);
            return true;
        }

        bool validate() const override
        {
            return result <= metaverse::LoginResult::Unavailable && nickname.size() <= maxNicknameBytes &&
                   guestToken.size() <= maxGuestTokenBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
            writer.writeUInt64(userId);
            writer.writeString(nickname);
            writer.writeString(guestToken);
        }

    public:
        metaverse::LoginResult result = metaverse::LoginResult::Ok;
        // 아래는 성공했을 때만 채움
        UserId userId = 0;
        // 정해 둔 닉네임. 비어 있으면 SetNickname으로 정해야 입장함
        std::string nickname;
        // 새 게스트일 때만 채움. 다시 받을 수 없으므로 클라이언트가 보관해야 함
        std::string guestToken;
    };

    class LinkGoogleResult : public realtimenet::Packet<EnginePacketId::S2C_LinkGoogleResult>
    {
    public:
        LinkGoogleResult() = default;
        explicit LinkGoogleResult(metaverse::LinkGoogleResult result) : result(result) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;

            if (!reader.readUInt16(value))
            {
                return false;
            }

            result = static_cast<metaverse::LinkGoogleResult>(value);
            return true;
        }

        bool validate() const override
        {
            return result <= metaverse::LinkGoogleResult::Unavailable;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
        }

    public:
        metaverse::LinkGoogleResult result = metaverse::LinkGoogleResult::Ok;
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
