#include "metaverse/server/EngineServer.hpp"

#include "Accounts.hpp"
#include "GoogleIdToken.hpp"
#include "realtimenet/network/Connection.hpp"
#include "realtimenet/utility/Log.hpp"

#include <utility>

namespace metaverse
{
    namespace
    {
        EngineServer::LoggedInAccount loggedIn(accounts::Account account)
        {
            return {account.userId, account.provider, std::move(account.nickname)};
        }
    } // namespace

    EngineServer::EngineServer(std::string configPath, std::unique_ptr<Cartridge> cartridge)
        : Server(std::move(configPath), makeProtocolVersion(cartridge->getProtocolVersion())),
          m_cartridge(std::move(cartridge))
    {
        registerConnectionHandler<c2s::GuestLogin>(
            [this](const auto &connection, const c2s::GuestLogin &) { handleGuestLogin(connection); });
        registerConnectionHandler<c2s::SocialLogin>(
            [this](const auto &connection, const c2s::SocialLogin &packet) { handleSocialLogin(connection, packet); });
        registerConnectionHandler<c2s::TokenLogin>(
            [this](const auto &connection, const c2s::TokenLogin &packet) { handleTokenLogin(connection, packet); });
        registerHandler<c2s::LinkAccount>(
            [this](const auto &session, const c2s::LinkAccount &packet) { handleLinkAccount(session, packet); });
        registerHandler<c2s::SetNickname>(
            [this](const auto &session, const c2s::SetNickname &packet) { handleSetNickname(session, packet); });
        m_cartridge->onLoad(*this);
    }

    EngineServer::~EngineServer() = default;

    void EngineServer::enableGoogleLogin(std::string clientId)
    {
        m_google = std::make_unique<GoogleIdTokenVerifier>(
            std::move(clientId), [this](std::function<void()> task) { post(std::move(task)); });
    }

    void EngineServer::enableGoogleLoginWithKeys(std::string clientId, std::string keysJson)
    {
        m_google = std::make_unique<GoogleIdTokenVerifier>(
            std::move(clientId), [this](std::function<void()> task) { post(std::move(task)); },
            [keysJson = std::move(keysJson)](std::string &) {
                return std::optional<GoogleKeys>(
                    GoogleKeys{keysJson, std::chrono::system_clock::now() + std::chrono::hours(24)});
            });
    }

    void EngineServer::onStart()
    {
        realtimenet::logInfo("Cartridge loaded: ", m_cartridge->getName(), " (protocol ",
                             static_cast<int>(m_cartridge->getProtocolVersion()), ")");

        if (!m_database.isRunning())
        {
            realtimenet::logWarning("No database, logins will be refused");
        }

        if (!m_google)
        {
            realtimenet::logInfo("Google login is not configured");
        }
    }

    void EngineServer::onStop()
    {
        if (m_google)
        {
            m_google->stop();
        }

        m_database.stop();
        m_pendingLogins.clear();
        m_cartridge->onServerStopped();
    }

    void EngineServer::onSessionResumed(const std::shared_ptr<realtimenet::Session> &session)
    {
        if (std::shared_ptr<User> user = m_users.find(session->getId()))
        {
            realtimenet::logInfo(user->getNickname(), " reconnected");
            m_cartridge->onUserReconnected(user);
        }
    }

    void EngineServer::onSessionDetached(const std::shared_ptr<realtimenet::Session> &session)
    {
        if (std::shared_ptr<User> user = m_users.find(session->getId()))
        {
            realtimenet::logInfo(user->getNickname(), " disconnected, waiting for reconnect");
            m_cartridge->onUserDisconnected(user);
        }
    }

    void EngineServer::onSessionEnded(const std::shared_ptr<realtimenet::Session> &session,
                                      realtimenet::SessionEndReason reason)
    {
        const auto account = m_accounts.find(session->getId());

        if (account == m_accounts.end())
        {
            return;
        }

        m_onlineUserIds.erase(account->second.userId);
        m_accounts.erase(account);

        std::shared_ptr<User> user = m_users.find(session->getId());

        if (!user)
        {
            return;
        }

        m_users.remove(user->getSessionId());
        realtimenet::logInfo(user->getNickname(), " left");
        m_cartridge->onUserLeft(user, reason);
    }

    bool EngineServer::beginLogin(const std::shared_ptr<realtimenet::Connection> &connection)
    {
        if (findSession(connection) || m_pendingLogins.contains(connection))
        {
            connection->send(s2c::LoginResult(LoginResult::AlreadyLoggedIn));
            return false;
        }

        if (!m_database.isRunning())
        {
            connection->send(s2c::LoginResult(LoginResult::Unavailable));
            return false;
        }

        m_pendingLogins.insert(connection);
        return true;
    }

    void EngineServer::handleGuestLogin(const std::shared_ptr<realtimenet::Connection> &connection)
    {
        if (!beginLogin(connection))
        {
            return;
        }

        m_database.execute([](pqxx::work &work) { return accounts::createGuest(work); },
                           [this, connection](std::optional<std::pair<accounts::Account, std::string>> created) {
                               if (!created)
                               {
                                   finishLogin(connection, LoginResult::Unavailable, {}, "");
                                   return;
                               }

                               finishLogin(connection, LoginResult::Ok, loggedIn(std::move(created->first)),
                                           std::move(created->second));
                           });
    }

    void EngineServer::handleTokenLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                                        const c2s::TokenLogin &packet)
    {
        if (!beginLogin(connection))
        {
            return;
        }

        m_database.execute(
            [token = packet.loginToken](pqxx::work &work) { return accounts::loginWithToken(work, token); },
            [this, connection](std::optional<std::optional<accounts::Account>> account) {
                if (!account)
                {
                    finishLogin(connection, LoginResult::Unavailable, {}, "");
                }
                else if (!*account)
                {
                    finishLogin(connection, LoginResult::InvalidToken, {}, "");
                }
                else
                {
                    // 같은 토큰을 계속 쓰므로 새로 주지 않음
                    finishLogin(connection, LoginResult::Ok, loggedIn(std::move(**account)), "");
                }
            });
    }

    void EngineServer::handleSocialLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                                         const c2s::SocialLogin &packet)
    {
        // 소셜 로그인 방식을 늘리면 여기서 그 검증기로 나눔
        if (packet.provider != AuthProvider::Google || !m_google)
        {
            connection->send(s2c::LoginResult(LoginResult::Unavailable));
            return;
        }

        if (!beginLogin(connection))
        {
            return;
        }

        m_google->verify(packet.credential, [this, connection](GoogleIdTokenResult result) {
            switch (result.status)
            {
                case GoogleIdTokenStatus::Valid:
                    loginWithSocialSubject(connection, AuthProvider::Google, std::move(result.subject));
                    return;
                case GoogleIdTokenStatus::Invalid:
                    realtimenet::logInfo(connection->getAddress(), " sent an invalid Google token: ", result.error);
                    finishLogin(connection, LoginResult::InvalidToken, {}, "");
                    return;
                case GoogleIdTokenStatus::Unavailable:
                    finishLogin(connection, LoginResult::Unavailable, {}, "");
                    return;
            }
        });
    }

    void EngineServer::loginWithSocialSubject(const std::shared_ptr<realtimenet::Connection> &connection,
                                              AuthProvider provider, std::string subject)
    {
        // 처음 보는 소셜 계정이면 새 계정을 만듦. 이 기기에서 다음에 쓸 로그인 토큰을 새로 줌
        m_database.execute(
            [provider, subject = std::move(subject)](pqxx::work &work) {
                std::optional<accounts::Account> found = accounts::login(work, provider, subject);
                accounts::Account account = found ? *found : accounts::create(work, provider, subject);
                std::string token = accounts::issueToken(work, account.userId);
                return std::pair{std::move(account), std::move(token)};
            },
            [this, connection](std::optional<std::pair<accounts::Account, std::string>> login) {
                if (!login)
                {
                    finishLogin(connection, LoginResult::Unavailable, {}, "");
                    return;
                }

                finishLogin(connection, LoginResult::Ok, loggedIn(std::move(login->first)), std::move(login->second));
            });
    }

    void EngineServer::finishLogin(const std::shared_ptr<realtimenet::Connection> &connection, LoginResult result,
                                   LoggedInAccount account, std::string loginToken)
    {
        const UserId userId = account.userId;

        // 서버가 멈추는 중이면 이미 비워 둠
        if (m_pendingLogins.erase(connection) == 0 || connection->isClosed())
        {
            return;
        }

        if (result == LoginResult::Ok && m_onlineUserIds.contains(userId))
        {
            result = LoginResult::AccountInUse;
        }

        if (result != LoginResult::Ok)
        {
            connection->send(s2c::LoginResult(result));
            return;
        }

        std::shared_ptr<realtimenet::Session> session = startSession(connection);

        if (!session)
        {
            return;
        }

        m_accounts.emplace(session->getId(), Account{userId});
        m_onlineUserIds.insert(userId);
        realtimenet::logInfo(connection->getAddress(), " logged in as user ", userId);
        session->send(s2c::LoginResult(userId, account.provider, account.nickname, std::move(loginToken)));

        if (!account.nickname.empty())
        {
            enter(session, userId, std::move(account.nickname));
        }
    }

    void EngineServer::handleLinkAccount(const std::shared_ptr<realtimenet::Session> &session,
                                         const c2s::LinkAccount &packet)
    {
        const auto account = m_accounts.find(session->getId());

        if (account == m_accounts.end())
        {
            session->send(s2c::LinkAccountResult(LinkAccountResult::NotLoggedIn));
            return;
        }

        if (packet.provider != AuthProvider::Google || !m_google || !m_database.isRunning() ||
            account->second.linkPending)
        {
            session->send(s2c::LinkAccountResult(LinkAccountResult::Unavailable));
            return;
        }

        account->second.linkPending = true;
        const UserId userId = account->second.userId;

        // 결과가 올 때 세션이 끝나 있을 수 있으므로 매번 다시 찾음
        auto finish = [this, session](LinkAccountResult result) {
            if (const auto found = m_accounts.find(session->getId()); found != m_accounts.end())
            {
                found->second.linkPending = false;
                session->send(s2c::LinkAccountResult(result));
            }
        };

        m_google->verify(packet.credential, [this, userId, finish](GoogleIdTokenResult verified) {
            if (verified.status != GoogleIdTokenStatus::Valid)
            {
                finish(verified.status == GoogleIdTokenStatus::Invalid ? LinkAccountResult::InvalidToken
                                                                       : LinkAccountResult::Unavailable);
                return;
            }

            m_database.execute(
                [userId, subject = std::move(verified.subject)](pqxx::work &work) {
                    return accounts::convertGuest(work, userId, AuthProvider::Google, subject);
                },
                [finish, userId](std::optional<accounts::ConvertOutcome> outcome) {
                    if (!outcome)
                    {
                        finish(LinkAccountResult::Unavailable);
                        return;
                    }

                    switch (*outcome)
                    {
                        case accounts::ConvertOutcome::Converted:
                            realtimenet::logInfo("User ", userId, " switched from guest to Google login");
                            finish(LinkAccountResult::Ok);
                            return;
                        case accounts::ConvertOutcome::NotGuest:
                            finish(LinkAccountResult::NotGuest);
                            return;
                        case accounts::ConvertOutcome::InUse:
                            finish(LinkAccountResult::AccountInUse);
                            return;
                    }
                });
        });
    }

    void EngineServer::handleSetNickname(const std::shared_ptr<realtimenet::Session> &session,
                                         const c2s::SetNickname &packet)
    {
        const auto account = m_accounts.find(session->getId());

        if (account == m_accounts.end())
        {
            session->send(s2c::SetNicknameResult(SetNicknameResult::NotLoggedIn, ""));
            return;
        }

        if (account->second.entered || account->second.nicknamePending)
        {
            session->send(s2c::SetNicknameResult(SetNicknameResult::AlreadySet, ""));
            return;
        }

        if (!isValidNickname(packet.nickname))
        {
            session->send(s2c::SetNicknameResult(SetNicknameResult::InvalidNickname, ""));
            return;
        }

        // 접속 중인 사람과 겹치면 DB까지 가지 않음. 접속하지 않은 계정과의 중복은 DB가 막음
        if (m_users.isNicknameTaken(packet.nickname))
        {
            session->send(s2c::SetNicknameResult(SetNicknameResult::NicknameTaken, ""));
            return;
        }

        if (!m_database.isRunning())
        {
            session->send(s2c::SetNicknameResult(SetNicknameResult::Unavailable, ""));
            return;
        }

        account->second.nicknamePending = true;
        const UserId userId = account->second.userId;

        m_database.execute(
            [userId, nickname = packet.nickname](pqxx::work &work) {
                return accounts::setNickname(work, userId, nickname);
            },
            [this, session, userId, nickname = packet.nickname](std::optional<accounts::NicknameOutcome> outcome) {
                const auto found = m_accounts.find(session->getId());

                if (found == m_accounts.end())
                {
                    return;
                }

                found->second.nicknamePending = false;
                SetNicknameResult result = SetNicknameResult::Unavailable;

                if (outcome)
                {
                    switch (*outcome)
                    {
                        case accounts::NicknameOutcome::Set:
                            result = SetNicknameResult::Ok;
                            break;
                        case accounts::NicknameOutcome::Taken:
                            result = SetNicknameResult::NicknameTaken;
                            break;
                        case accounts::NicknameOutcome::AlreadySet:
                            result = SetNicknameResult::AlreadySet;
                            break;
                    }
                }

                // DB를 기다리는 사이 같은 닉네임으로 입장한 사람이 있으면 DB가 막았으므로 여기 오지 않음
                if (result != SetNicknameResult::Ok)
                {
                    session->send(s2c::SetNicknameResult(result, ""));
                    return;
                }

                session->send(s2c::SetNicknameResult(SetNicknameResult::Ok, nickname));
                enter(session, userId, nickname);
            });
    }

    void EngineServer::enter(const std::shared_ptr<realtimenet::Session> &session, UserId userId, std::string nickname)
    {
        std::shared_ptr<User> user = m_users.add(session, userId, std::move(nickname));

        // 닉네임은 DB에서 유일하고 같은 계정은 두 번 로그인하지 못하므로 실패하지 않음
        if (!user)
        {
            realtimenet::logError("User ", userId, " could not enter");
            session->close();
            return;
        }

        m_accounts[session->getId()].entered = true;
        realtimenet::logInfo("User ", userId, " entered as ", user->getNickname());
        m_cartridge->onUserEntered(user);
    }
} // namespace metaverse
