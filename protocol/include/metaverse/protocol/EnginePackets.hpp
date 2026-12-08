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
//   1. 처음: GuestLogin(새 게스트) 또는 SocialLogin(구글 등) → LoginResult (userId, 방식, 닉네임, 로그인 토큰)
//      다음부터: 보관한 로그인 토큰으로 TokenLogin → LoginResult (로그인 토큰은 비어 있음, 그대로 계속 씀)
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음
//   로그인한 뒤 게스트라면 LinkAccount로 소셜 계정으로 바꿀 수 있음 (계정 하나에 로그인 수단 하나)
namespace metaverse::c2s
{
    // 새 게스트 계정을 만들어 로그인. 결과의 로그인 토큰을 잃으면 그 게스트 계정에는 다시 들어올 수 없음
    class GuestLogin : public realtimenet::Packet<EnginePacketId::C2S_GuestLogin>
    {
    public:
        bool read(realtimenet::PacketReader &) override
        {
            return true;
        }

        void write(realtimenet::PacketWriter &) const override {}
    };

    // 소셜 로그인으로 받은 자격 증명으로 로그인. 처음 보는 소셜 계정이면 새 계정을 만듦
    class SocialLogin : public realtimenet::Packet<EnginePacketId::C2S_SocialLogin>
    {
    public:
        SocialLogin() = default;
        SocialLogin(AuthProvider provider, std::string credential)
            : provider(provider), credential(std::move(credential))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            return readSocialCredential(reader, provider, credential);
        }

        bool validate() const override
        {
            return isSocialProvider(provider) && !credential.empty() && credential.size() <= maxSocialCredentialBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(provider));
            writer.writeString(credential);
        }

        static bool readSocialCredential(realtimenet::PacketReader &reader, AuthProvider &provider,
                                         std::string &credential)
        {
            std::uint16_t value = 0;

            if (!reader.readUInt16(value) || !reader.readString(credential))
            {
                return false;
            }

            provider = static_cast<AuthProvider>(value);
            return true;
        }

    public:
        AuthProvider provider = AuthProvider::Google;
        // 구글은 ID 토큰(JWT)
        std::string credential;
    };

    // 전에 받아 보관한 로그인 토큰으로 로그인
    class TokenLogin : public realtimenet::Packet<EnginePacketId::C2S_TokenLogin>
    {
    public:
        TokenLogin() = default;
        explicit TokenLogin(std::string loginToken) : loginToken(std::move(loginToken)) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            return reader.readString(loginToken);
        }

        bool validate() const override
        {
            return !loginToken.empty() && loginToken.size() <= maxLoginTokenBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeString(loginToken);
        }

    public:
        std::string loginToken;
    };

    // 게스트 계정을 소셜 계정으로 바꿈. 그 뒤로는 그 소셜 로그인으로 같은 계정에 들어옴
    // 이미 받은 로그인 토큰은 그대로 쓸 수 있음
    class LinkAccount : public realtimenet::Packet<EnginePacketId::C2S_LinkAccount>
    {
    public:
        LinkAccount() = default;
        LinkAccount(AuthProvider provider, std::string credential)
            : provider(provider), credential(std::move(credential))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            return SocialLogin::readSocialCredential(reader, provider, credential);
        }

        bool validate() const override
        {
            return isSocialProvider(provider) && !credential.empty() && credential.size() <= maxSocialCredentialBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(provider));
            writer.writeString(credential);
        }

    public:
        AuthProvider provider = AuthProvider::Google;
        std::string credential;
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
        LoginResult(UserId userId, AuthProvider provider, std::string nickname, std::string loginToken)
            : userId(userId), provider(provider), nickname(std::move(nickname)), loginToken(std::move(loginToken))
        {
        }

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;
            std::uint16_t providerValue = 0;

            if (!reader.readUInt16(value) || !reader.readUInt64(userId) || !reader.readUInt16(providerValue) ||
                !reader.readString(nickname) || !reader.readString(loginToken))
            {
                return false;
            }

            result = static_cast<metaverse::LoginResult>(value);
            provider = static_cast<AuthProvider>(providerValue);
            return true;
        }

        bool validate() const override
        {
            return result <= metaverse::LoginResult::Unavailable && nickname.size() <= maxNicknameBytes &&
                   loginToken.size() <= maxLoginTokenBytes;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
            writer.writeUInt64(userId);
            writer.writeUInt16(static_cast<std::uint16_t>(provider));
            writer.writeString(nickname);
            writer.writeString(loginToken);
        }

    public:
        metaverse::LoginResult result = metaverse::LoginResult::Ok;
        // 아래는 성공했을 때만 채움
        UserId userId = 0;
        // 이 계정의 로그인 방식. 게스트면 계정 연동을 권할 수 있음
        AuthProvider provider = AuthProvider::Guest;
        // 정해 둔 닉네임. 비어 있으면 SetNickname으로 정해야 입장함
        std::string nickname;
        // GuestLogin, SocialLogin일 때만 새로 줌. 클라이언트가 보관해 다음에 TokenLogin으로 보냄
        std::string loginToken;
    };

    class LinkAccountResult : public realtimenet::Packet<EnginePacketId::S2C_LinkAccountResult>
    {
    public:
        LinkAccountResult() = default;
        explicit LinkAccountResult(metaverse::LinkAccountResult result) : result(result) {}

        bool read(realtimenet::PacketReader &reader) override
        {
            std::uint16_t value = 0;

            if (!reader.readUInt16(value))
            {
                return false;
            }

            result = static_cast<metaverse::LinkAccountResult>(value);
            return true;
        }

        bool validate() const override
        {
            return result <= metaverse::LinkAccountResult::Unavailable;
        }

        void write(realtimenet::PacketWriter &writer) const override
        {
            writer.writeUInt16(static_cast<std::uint16_t>(result));
        }

    public:
        metaverse::LinkAccountResult result = metaverse::LinkAccountResult::Ok;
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
