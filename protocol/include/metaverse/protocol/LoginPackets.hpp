#pragma once

#include "metaverse/protocol/PacketIds.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/packet/PacketReader.hpp"
#include "realtimenet/packet/PacketWriter.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// 로그인과 닉네임 패킷, 그 결과 코드와 값 규칙. 받은 값은 믿을 수 없으므로 validate()에서 값 규칙 검사 필수
//
// 로그인 흐름
//   0. 로그인(게스트, 구글)과 계정 연동은 로그인 API 서버(HTTP)가 맡음. 클라이언트는 거기서 입장권을 받아 옴
//   1. TicketLogin(입장권) → LoginResult (userId, 로그인 방식, 닉네임)
//      같은 계정이 이미 접속해 있으면 AccountInUse. 사용자가 원하면 replaceExisting을 켜고 새 입장권으로 다시 보내
//      기존 세션을 끝내고(그쪽에는 Kicked) 들어감
//   2. 닉네임이 비어 있으면 SetNickname → SetNicknameResult
//   3. 닉네임이 정해지면 입장해 콘텐츠 패킷을 주고받음

namespace metaverse
{
    // 닉네임 글자 수(유니코드 코드 포인트 기준)
    constexpr std::size_t minNicknameLength = 1;
    constexpr std::size_t maxNicknameLength = 12;

    // UTF-8 한 글자는 최대 4바이트. 이보다 길면 조작된 패킷으로 보고 연결을 끊음
    constexpr std::size_t maxNicknameBytes = maxNicknameLength * 4;

    // 사용자를 가리키는 값. 공용 계정 DB의 account_id
    using UserId = std::uint64_t;

    // 로그인 방식. DB auth_providers 테이블의 번호와 같아야 함
    enum class AuthProvider : std::uint16_t
    {
        Guest = 0,
        Google = 1,
    };

    // 소셜 로그인 방식인지 (게스트가 아니고 아는 번호)
    constexpr bool isSocialProvider(AuthProvider provider)
    {
        return provider == AuthProvider::Google;
    }

    // 입장권: 로그인 API 서버(apps/login-api)가 로그인한 사용자에게 주는, 서비스 하나용 일회용 값(서명한 base64url,
    // 서비스 이름이 길면 200자 안팎). 클라이언트가 게임 서버에 TicketLogin으로 보내면 그 계정으로 로그인함
    // 잠깐(기본 1분)만 쓸 수 있음
    constexpr std::size_t maxTicketBytes = 256;

    enum class LoginResult : std::uint16_t
    {
        Ok = 0,
        InvalidTicket = 1,   // 서명이 틀렸거나, 다른 서비스용이거나, 이미 썼거나, 기한이 지남
        AlreadyLoggedIn = 2, // 이 연결은 이미 로그인함
        AccountInUse = 3,    // 같은 계정이 다른 연결로 접속해 있음
        Unavailable = 4,     // 서비스 DB나 입장권 키가 없거나 잠시 쓸 수 없음
    };

    enum class SetNicknameResult : std::uint16_t
    {
        Ok = 0,
        InvalidNickname = 1, // 규칙에 맞지 않음 (isValidNickname)
        NicknameTaken = 2,
        NotLoggedIn = 3,
        AlreadySet = 4, // 닉네임은 한 번만 정함
        Unavailable = 5,
    };

    // 올바른 UTF-8이고, 글자 수가 범위 안이고, 제어 문자가 없고, 앞뒤에 공백이 없어야 함
    // 클라이언트(TypeScript)도 같은 규칙으로 미리 검사함
    constexpr bool isValidNickname(std::string_view nickname)
    {
        if (nickname.empty() || nickname.size() > maxNicknameBytes || nickname.front() == ' ' || nickname.back() == ' ')
        {
            return false;
        }

        std::size_t length = 0;
        std::size_t i = 0;

        while (i < nickname.size())
        {
            const auto lead = static_cast<unsigned char>(nickname[i]);
            std::size_t extra = 0;
            char32_t codePoint = 0;

            if (lead < 0x80)
            {
                codePoint = lead;
            }
            else if ((lead & 0xE0) == 0xC0)
            {
                extra = 1;
                codePoint = lead & 0x1F;
            }
            else if ((lead & 0xF0) == 0xE0)
            {
                extra = 2;
                codePoint = lead & 0x0F;
            }
            else if ((lead & 0xF8) == 0xF0)
            {
                extra = 3;
                codePoint = lead & 0x07;
            }
            else
            {
                return false;
            }

            // 이어지는 바이트가 모자람
            if (i + extra >= nickname.size())
            {
                return false;
            }

            for (std::size_t k = 1; k <= extra; ++k)
            {
                const auto next = static_cast<unsigned char>(nickname[i + k]);

                if ((next & 0xC0) != 0x80)
                {
                    return false;
                }

                codePoint = codePoint << 6 | (next & 0x3F);
            }

            // 너무 긴 인코딩, 서로게이트, 범위 밖
            constexpr char32_t minByLength[] = {0, 0x80, 0x800, 0x10000};

            if (codePoint < minByLength[extra] || (codePoint >= 0xD800 && codePoint <= 0xDFFF) || codePoint > 0x10FFFF)
            {
                return false;
            }

            // C0, DEL, C1 제어 문자
            if (codePoint < 0x20 || (codePoint >= 0x7F && codePoint < 0xA0))
            {
                return false;
            }

            i += extra + 1;
            ++length;
        }

        return length >= minNicknameLength && length <= maxNicknameLength;
    }
} // namespace metaverse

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
