#pragma once

#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/Database.hpp"
#include "metaverse/server/User.hpp"
#include "metaverse/server/UserManager.hpp"
#include "realtimenet/server/Server.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace metaverse
{
    class GoogleIdTokenVerifier;
    struct GoogleIdTokenResult;

    // 엔진 서버. 게스트, 소셜(구글), 로그인 토큰 로그인을 받아 세션을 시작하고, 닉네임이 정해지면 User를 만들어
    // 입장시킴 세션이 끝나면 User를 지움. 계정은 DB에 있으므로 로그인하려면 startAccountDatabase()가 필요함 게임 규칙은
    // 끼운 Cartridge에 맡김. 콘텐츠는 이걸 상속하지 않고 Cartridge를 구현함 핸들러와 훅은 모두 네트워크 스레드에서 호출
    class EngineServer final : public realtimenet::Server
    {
    public:
        // 로그인한 계정
        struct LoggedInAccount
        {
            UserId userId = 0;
            AuthProvider provider = AuthProvider::Guest;
            std::string nickname;
        };

        // configPath는 설정 파일 경로. 비어 있으면 실행 파일 옆의 server-config.jsonc
        // 카트리지의 onLoad()를 여기서 부름
        EngineServer(std::string configPath, std::unique_ptr<Cartridge> cartridge);

        ~EngineServer() override;

        // 계정 DB(모든 게임이 같이 씀, 개발용 metaverse_account_dev). 로그인하려면 run() 전에 호출
        // 접속을 확인하고 DB 스레드를 시작함. 실패하면 이유를 표준 오류로 출력하고 false
        // 접속 문자열 예: postgresql://user:pass@host:5432/metaverse_account_dev
        bool startAccountDatabase(std::string connectionString)
        {
            return m_database.start(std::move(connectionString));
        }

        // 구글 로그인을 쓰면 run() 전에 호출. clientId는 구글 클라우드 콘솔의 OAuth 웹 클라이언트 ID
        // 부르지 않으면 구글 로그인과 연동은 Unavailable로 거절함
        void enableGoogleLogin(std::string clientId);

        // 테스트용. 구글에서 받지 않고 주어진 공개 키(JWKS JSON)로 검증함
        void enableGoogleLoginWithKeys(std::string clientId, std::string keysJson);

        // 입장한(닉네임을 정한) 사용자에게서만 받는 패킷. Cartridge::onLoad()에서 등록함
        // handler(const std::shared_ptr<User>&, const T&)
        template <typename T, typename Handler> bool registerUserHandler(Handler handler)
        {
            static_assert(T::id >= firstContentPacketId, "content packet id must be firstContentPacketId or greater");

            return registerHandler<T>(
                [this, handler = std::move(handler)](const std::shared_ptr<realtimenet::Session> &session,
                                                     const T &packet) mutable {
                    if (std::shared_ptr<User> user = m_users.find(session->getId()))
                    {
                        handler(user, packet);
                    }
                });
        }

        // 계정 DB. 게임 데이터 테이블은 여기에 두지 않음(게임마다 따로 둘 DB를 쓸 것)
        // startAccountDatabase()를 부르지 않았으면 execute()한 작업은 버려짐
        Database &getAccountDatabase()
        {
            return m_database;
        }

        // 네트워크 스레드에서만 씀
        UserManager &getUsers()
        {
            return m_users;
        }

        const UserManager &getUsers() const
        {
            return m_users;
        }

        const Cartridge &getCartridge() const
        {
            return *m_cartridge;
        }

    private:
        void onStart() override;

        // DB 작업이 카트리지를 쓸 수 있으므로 카트리지가 사라지기 전에 DB 스레드를 멈춤
        void onStop() override;

        void onSessionResumed(const std::shared_ptr<realtimenet::Session> &session) override;

        void onSessionDetached(const std::shared_ptr<realtimenet::Session> &session) override;

        void onSessionEnded(const std::shared_ptr<realtimenet::Session> &session,
                            realtimenet::SessionEndReason reason) override;

        // 로그인 요청을 받아 둠. 이미 로그인했거나 처리 중이면 결과를 보내고 false
        bool beginLogin(const std::shared_ptr<realtimenet::Connection> &connection);

        void handleGuestLogin(const std::shared_ptr<realtimenet::Connection> &connection);

        void handleTokenLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                              const c2s::TokenLogin &packet);

        void handleSocialLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                               const c2s::SocialLogin &packet);

        void loginWithSocialSubject(const std::shared_ptr<realtimenet::Connection> &connection, AuthProvider provider,
                                    std::string subject);

        // DB 작업이 끝난 뒤. result가 Ok가 아니면 실패를 알림. loginToken은 새로 줄 때만 채움
        void finishLogin(const std::shared_ptr<realtimenet::Connection> &connection, LoginResult result,
                         LoggedInAccount account, std::string loginToken);

        void handleLinkAccount(const std::shared_ptr<realtimenet::Session> &session, const c2s::LinkAccount &packet);

        void handleSetNickname(const std::shared_ptr<realtimenet::Session> &session, const c2s::SetNickname &packet);

        // 닉네임이 정해진 계정을 User로 만들어 입장시킴
        void enter(const std::shared_ptr<realtimenet::Session> &session, UserId userId, std::string nickname);

    private:
        // 로그인한 세션 (입장 전 포함)
        struct Account
        {
            UserId userId = 0;
            bool entered = false;
            bool nicknamePending = false;
            bool linkPending = false;
        };

        // DB 작업과 핸들러가 카트리지를 쓰므로 가장 먼저 만들고 가장 나중에 없앰
        const std::unique_ptr<Cartridge> m_cartridge;
        UserManager m_users;
        std::unordered_map<User::SessionId, Account> m_accounts;
        // 접속 중인 계정. 같은 계정으로 두 번 로그인하지 못하게 함
        std::unordered_set<UserId> m_onlineUserIds;
        // DB나 구글 검증을 기다리는 로그인. 결과가 올 때까지 연결을 붙잡아 둠
        std::unordered_set<std::shared_ptr<realtimenet::Connection>> m_pendingLogins;
        Database m_database{[this](std::function<void()> task) { post(std::move(task)); }};
        std::unique_ptr<GoogleIdTokenVerifier> m_google;
    };
} // namespace metaverse
