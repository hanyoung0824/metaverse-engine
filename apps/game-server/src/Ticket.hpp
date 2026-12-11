#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 입장권. 로그인 API 서버(apps/login-api/internal/ticket)가 Ed25519로 서명하고, 게임 서버는 공개 키로 확인만 함
// 형식은 그쪽 파일 맨 위에 있음. 두 쪽 테스트가 같은 골든 입장권을 확인함(tests/TicketTests.cpp)
// 한 번만 쓰게 하는 것은 서비스 DB의 used_tickets가 맡음(Players.hpp의 redeemTicket)
namespace metaverse::tickets
{
    // 로그인 API 서버의 ticket.MaxLifetime과 같음. 이보다 먼 만료 시각은 받지 않음
    constexpr std::int64_t maxLifetimeSeconds = 600;

    // 두 서버의 시계가 조금 어긋나도 받도록 만료 시각 뒤로 이만큼 더 받음
    constexpr std::int64_t clockSkewSeconds = 30;

    struct Ticket
    {
        AuthProvider provider = AuthProvider::Guest;
        UserId userId = 0;
        // 유닉스 초
        std::int64_t expiresAt = 0;
        std::array<std::uint8_t, 16> nonce{};
        std::string service;

        // DB에 남기는 nonce (16진수)
        std::string nonceHex() const;
    };

    enum class Check
    {
        Ok,
        Malformed,    // 형식이 틀림
        BadSignature, // 아는 공개 키로 서명하지 않음
        WrongService, // 다른 서비스용
        Expired,      // 기한이 지났거나 너무 먼 미래
    };

    // 서비스 이름 규칙(로그인 API 서버의 ticket.ValidService와 같음): 소문자, 숫자, -(맨 앞 제외), 1~64자
    bool isValidService(std::string_view name);

    // base64url(패딩 없음) 디코딩. 틀린 글자가 있으면 nullopt
    std::optional<std::vector<std::uint8_t>> decodeBase64Url(std::string_view text);

    std::string encodeBase64Url(const std::uint8_t *data, std::size_t size);

    // 공개 키들로 입장권을 확인함. 키를 바꿀 때는 새 키와 옛 키를 함께 넣어 둠
    class Verifier
    {
    public:
        Verifier();
        ~Verifier();
        Verifier(Verifier &&) noexcept;
        Verifier &operator=(Verifier &&) noexcept;

        // 공개 키(32바이트, base64url)를 더함. 틀린 키면 false
        bool addPublicKey(std::string_view base64Url);

        bool hasKeys() const;

        // now는 유닉스 초. Ok일 때만 ticket을 채움
        Check verify(std::string_view text, std::string_view service, std::int64_t now, Ticket &ticket) const;

    private:
        struct Keys;
        std::unique_ptr<Keys> m_keys;
    };

    // 서명 키(Ed25519 시드 32바이트, base64url)의 공개 키. 틀린 키면 nullopt. 테스트에서 씀
    std::optional<std::string> publicKeyOf(std::string_view signingKey);

    // 입장권을 만듦. 엔진은 쓰지 않고 테스트(로그인 API 서버 대신)에서 씀. signingKey는 Ed25519 시드 32바이트(base64url)
    // 실패하면(틀린 키, 서비스 이름) nullopt
    std::optional<std::string> sign(std::string_view signingKey, const Ticket &ticket);
} // namespace metaverse::tickets
