#pragma once

#include <chrono>
#include <memory>
#include <string>

// 로그인 서버. 모든 게임이 같이 쓰는 계정 DB로 게스트, 소셜(구글) 로그인과 계정 연동을 HTTP로 처리함
// 로그인에 성공하면 로그인 토큰을 HttpOnly 쿠키로 심고, 게임에 들어갈 때는 그 쿠키로 일회용 입장권을 받아 감
// 게임 서버는 입장권만 받으므로 쿠키나 소셜 로그인을 다루지 않음
//
// API (요청, 응답 본문은 JSON. POST는 Content-Type: application/json이어야 함)
//   GET  /auth/me      쿠키의 계정             → 200 { account } | 401 NotLoggedIn
//   POST /auth/guest   새 게스트 계정을 만듦     → 200 { account } + 쿠키
//   POST /auth/social  { provider, credential } → 200 { account } + 쿠키 | 401 InvalidCredential
//   POST /auth/link    { provider, credential } → 200 { account } | 401 NotLoggedIn, InvalidCredential
//                                                 | 409 NotGuest, AccountInUse
//   POST /auth/ticket  게임 서버 입장권           → 200 { ticket, account } | 401 NotLoggedIn
//   POST /auth/logout  쿠키의 로그인 토큰을 지움   → 200 {}
//   account = { "userId": "123"(문자열), "provider": 0 게스트 | 1 구글, "nickname": "" }
//   실패하면 { "error": "이름" }. DB나 그 소셜 로그인 설정이 없으면 503 Unavailable
namespace metaverse
{
    struct LoginSettings
    {
        // 개발 중에는 웹 개발 서버(Vite)가 /auth를 이 주소로 넘겨 줌. 운영에서는 앞의 프록시가 넘김
        std::string address = "127.0.0.1";
        // 0이면 남는 포트(테스트용). getPort()로 알 수 있음
        unsigned short port = 8080;
        std::string accountDatabaseUrl;
        // 비어 있으면 구글 로그인과 연동은 Unavailable
        std::string googleClientId;
        // HTTPS로 서비스하면 true. 쿠키에 Secure를 붙여 HTTPS로만 보내게 함
        bool secureCookie = false;
        std::chrono::seconds ticketLifetime{60};
        std::chrono::seconds cookieLifetime{std::chrono::hours(24 * 365)};
    };

    class LoginServer
    {
    public:
        explicit LoginServer(LoginSettings settings);
        ~LoginServer();

        LoginServer(const LoginServer &) = delete;
        LoginServer &operator=(const LoginServer &) = delete;

        // 테스트용. 구글에서 받지 않고 주어진 공개 키(JWKS JSON)로 검증함. start() 전에 부름
        void useGoogleKeys(std::string keysJson);

        // DB에 접속하고 포트를 엶. 실패하면 이유를 표준 오류로 출력하고 false
        bool start();

        // stop()을 부를 때까지 부른 스레드에서 요청을 처리함
        void run();

        // 어느 스레드에서든 부를 수 있음
        void stop();

        unsigned short getPort() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
} // namespace metaverse
