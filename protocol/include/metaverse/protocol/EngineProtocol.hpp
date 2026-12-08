#pragma once

#include "realtimenet/packet/Packet.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace metaverse
{
    // 엔진이 쓰는 패킷 id. 콘텐츠 패킷은 firstContentPacketId부터 사용
    enum class EnginePacketId : std::uint16_t
    {
        C2S_GuestLogin = realtimenet::firstAppPacketId,
        C2S_SocialLogin,
        C2S_TokenLogin,
        S2C_LoginResult,
        C2S_LinkAccount,
        S2C_LinkAccountResult,
        C2S_SetNickname,
        S2C_SetNicknameResult,
    };

    constexpr std::uint16_t firstContentPacketId = 64;

    // 엔진 패킷 형식이나 의미를 바꾸면 올림
    constexpr std::uint8_t engineProtocolVersion = 3;

    // realtime-net에 넘기는 프로토콜 버전. 상위 바이트가 엔진, 하위 바이트가 콘텐츠
    // 둘 중 하나라도 서버와 클라이언트가 다르면 서버가 접속 직후 끊음
    constexpr std::uint16_t makeProtocolVersion(std::uint8_t contentProtocolVersion)
    {
        return static_cast<std::uint16_t>(engineProtocolVersion << 8 | contentProtocolVersion);
    }

    // 닉네임 글자 수(유니코드 코드 포인트 기준)
    constexpr std::size_t minNicknameLength = 1;
    constexpr std::size_t maxNicknameLength = 12;

    // UTF-8 한 글자는 최대 4바이트. 이보다 길면 조작된 패킷으로 보고 연결을 끊음
    constexpr std::size_t maxNicknameBytes = maxNicknameLength * 4;

    // 사용자를 가리키는 값. DB의 account_id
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

    // 로그인 토큰: 로그인에 성공하면 서버가 주는 비밀 값(무작위 32바이트, base64url). 클라이언트가 보관했다가
    //   다음에 TokenLogin으로 보내면 다시 로그인하지 않고 같은 계정으로 들어옴. 게스트는 이것이 유일한 열쇠
    // 소셜 자격 증명: 클라이언트가 소셜 로그인으로 받은 값. 구글은 ID 토큰(JWT, 1~2KB)
    constexpr std::size_t maxLoginTokenBytes = 64;
    constexpr std::size_t maxSocialCredentialBytes = 3072;

    enum class LoginResult : std::uint16_t
    {
        Ok = 0,
        InvalidToken = 1,    // 모르는 로그인 토큰이거나 검증에 실패한 소셜 자격 증명
        AlreadyLoggedIn = 2, // 이 연결은 이미 로그인함
        AccountInUse = 3,    // 같은 계정이 다른 연결로 접속해 있음
        Unavailable = 4,     // DB나 그 소셜 로그인 설정이 없거나 잠시 쓸 수 없음
    };

    enum class LinkAccountResult : std::uint16_t
    {
        Ok = 0,
        InvalidToken = 1,
        NotLoggedIn = 2,
        NotGuest = 3,     // 게스트 계정이 아님 (이미 소셜 계정)
        AccountInUse = 4, // 그 소셜 계정으로 이미 다른 계정이 있음
        Unavailable = 5,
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
