#include "metaverse/server/EngineServer.hpp"

#include "Players.hpp"
#include "Ticket.hpp"
#include "metaverse/protocol/WorldPackets.hpp"
#include "realtimenet/network/Connection.hpp"
#include "realtimenet/utility/Log.hpp"

#include <chrono>
#include <iostream>
#include <utility>

namespace metaverse
{
    EngineServer::EngineServer(std::string configPath, std::unique_ptr<Cartridge> cartridge,
                               nlohmann::json cartridgeConfig)
        : Server(std::move(configPath), makeProtocolVersion(cartridge->getProtocolVersion())),
          m_cartridgeConfig(std::move(cartridgeConfig)), m_cartridge(std::move(cartridge))
    {
        registerConnectionHandler<c2s::TicketLogin>(
            [this](const auto &connection, const c2s::TicketLogin &packet) { handleTicketLogin(connection, packet); });
        registerHandler<c2s::SetNickname>(
            [this](const auto &session, const c2s::SetNickname &packet) { handleSetNickname(session, packet); });
        m_cartridge->onLoad(*this);
    }

    EngineServer::~EngineServer() = default;

    bool EngineServer::setLogin(std::string service, const std::vector<std::string> &publicKeys)
    {
        if (m_started)
        {
            std::cerr << "setLogin() must be called before run()\n";
            return false;
        }

        if (!tickets::isValidService(service))
        {
            std::cerr << "Invalid service name \"" << service << "\" (lowercase letters, digits and -)\n";
            return false;
        }

        auto verifier = std::make_unique<tickets::Verifier>();

        for (const std::string &key : publicKeys)
        {
            if (!verifier->addPublicKey(key))
            {
                std::cerr << "Invalid ticket public key \"" << key << "\" (32 bytes in base64url)\n";
                return false;
            }
        }

        m_service = std::move(service);
        m_tickets = std::move(verifier);
        return true;
    }

    bool EngineServer::enableWorld(WorldSettings settings)
    {
        if (m_world || m_started)
        {
            realtimenet::logError("enableWorld() must be called once, in Cartridge::onLoad()");
            return false;
        }

        if (settings.snapshotInterval.count() <= 0 || settings.maxSpeed <= 0 || settings.movesPerSecond <= 0 ||
            settings.moveBurst < 1)
        {
            realtimenet::logError("enableWorld(): snapshotInterval, maxSpeed and the move rate must be positive");
            return false;
        }

        m_world = std::make_unique<World>(std::move(settings));
        // 엔진 패킷이라 registerUserHandler()(콘텐츠 패킷용)를 쓰지 않음. 입장한 사용자에게서만 받음
        registerHandler<c2s::Move>(
            [this](const std::shared_ptr<realtimenet::Session> &session, const c2s::Move &packet) {
                if (std::shared_ptr<User> user = m_users.find(session->getId()))
                {
                    m_world->handleMove(*user, packet);
                }
            });
        addTimer(m_world->getSettings().snapshotInterval, [this] { m_world->sendSnapshot(); });
        return true;
    }

    void EngineServer::onStart()
    {
        m_started = true;

        realtimenet::logInfo("Cartridge loaded: ", m_cartridge->getName(), " (protocol ",
                             static_cast<int>(m_cartridge->getProtocolVersion()), ")");

        if (!m_database.isRunning())
        {
            realtimenet::logWarning("No service database, logins will be refused");
        }

        if (!m_tickets || !m_tickets->hasKeys())
        {
            realtimenet::logWarning("No service name or ticket public keys, logins will be refused");
        }
        else
        {
            realtimenet::logInfo("Accepting tickets for service ", m_service);
        }
    }

    void EngineServer::onStop()
    {
        m_database.stop();
        m_pendingLogins.clear();
        m_cartridge->onServerStopped();
    }

    void EngineServer::onSessionResumed(const std::shared_ptr<realtimenet::Session> &session)
    {
        if (std::shared_ptr<User> user = m_users.find(session->getId()))
        {
            realtimenet::logInfo(user->getNickname(), " reconnected");

            if (m_world)
            {
                m_world->resend(*user);
            }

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

        m_onlineSessions.erase(account->second.userId);
        m_accounts.erase(account);

        std::shared_ptr<User> user = m_users.find(session->getId());

        if (!user)
        {
            return;
        }

        if (m_world)
        {
            m_world->remove(*user);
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

        if (!m_database.isRunning() || !m_tickets || !m_tickets->hasKeys())
        {
            connection->send(s2c::LoginResult(LoginResult::Unavailable));
            return false;
        }

        m_pendingLogins.insert(connection);
        return true;
    }

    void EngineServer::handleTicketLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                                         const c2s::TicketLogin &packet)
    {
        if (!beginLogin(connection))
        {
            return;
        }

        // 서명과 서비스, 기한은 DB 없이 여기서 확인함. 한 번만 쓰는 것은 서비스 DB가 막음
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
        tickets::Ticket ticket;
        const tickets::Check check = m_tickets->verify(packet.ticket, m_service, now, ticket);

        if (check != tickets::Check::Ok)
        {
            // 다른 서비스용이거나 기한이 지난 것은 설정이나 시계 문제일 수 있어 남김. 나머지는 조작이나 잡음
            if (check == tickets::Check::WrongService || check == tickets::Check::Expired)
            {
                realtimenet::logInfo(connection->getAddress(), " sent a ticket ",
                                     check == tickets::Check::Expired ? "that expired" : "for another service");
            }

            finishLogin(connection, LoginResult::InvalidTicket, {});
            return;
        }

        m_database.execute(
            [userId = ticket.userId, nonce = ticket.nonceHex(), expiresAt = ticket.expiresAt](pqxx::work &work) {
                return players::redeemTicket(work, userId, nonce, expiresAt);
            },
            [this, connection, ticket, replaceExisting = packet.replaceExisting](
                std::optional<std::optional<std::string>> nickname) {
                if (!nickname)
                {
                    finishLogin(connection, LoginResult::Unavailable, {});
                }
                else if (!*nickname)
                {
                    finishLogin(connection, LoginResult::InvalidTicket, {});
                }
                else
                {
                    finishLogin(connection, LoginResult::Ok, {ticket.userId, ticket.provider, std::move(**nickname)},
                                replaceExisting);
                }
            });
    }

    void EngineServer::finishLogin(const std::shared_ptr<realtimenet::Connection> &connection, LoginResult result,
                                   LoggedInAccount account, bool replaceExisting)
    {
        const UserId userId = account.userId;

        // 서버가 멈추는 중이면 이미 비워 둠
        if (m_pendingLogins.erase(connection) == 0 || connection->isClosed())
        {
            return;
        }

        if (result == LoginResult::Ok && replaceExisting)
        {
            // 기존 세션을 끝냄. 그쪽 클라이언트는 Kicked를 받고, onSessionEnded가 바로 불려 m_onlineSessions에서 빠짐
            const auto online = m_onlineSessions.find(userId);

            if (online != m_onlineSessions.end())
            {
                if (const std::shared_ptr<realtimenet::Session> previous = online->second.lock())
                {
                    realtimenet::logInfo("user ", userId, " logged in again from ", connection->getAddress(),
                                         ", closing the previous session");
                    previous->close();
                }
                else
                {
                    m_onlineSessions.erase(online);
                }
            }
        }

        if (result == LoginResult::Ok && m_onlineSessions.contains(userId))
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
        m_onlineSessions.emplace(userId, session);
        realtimenet::logInfo(connection->getAddress(), " logged in as user ", userId);
        session->send(s2c::LoginResult(userId, account.provider, account.nickname));

        if (!account.nickname.empty())
        {
            enter(session, userId, std::move(account.nickname));
        }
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
                return players::setNickname(work, userId, nickname);
            },
            [this, session, userId, nickname = packet.nickname](std::optional<players::NicknameOutcome> outcome) {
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
                        case players::NicknameOutcome::Set:
                            result = SetNicknameResult::Ok;
                            break;
                        case players::NicknameOutcome::Taken:
                            result = SetNicknameResult::NicknameTaken;
                            break;
                        case players::NicknameOutcome::AlreadySet:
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

        // 닉네임은 서비스 DB에서 유일하고 같은 계정은 두 번 로그인하지 못하므로 실패하지 않음
        if (!user)
        {
            realtimenet::logError("User ", userId, " could not enter");
            session->close();
            return;
        }

        m_accounts[session->getId()].entered = true;
        realtimenet::logInfo("User ", userId, " entered as ", user->getNickname());

        // 카트리지가 onUserEntered()에서 월드 자세를 볼 수 있게 먼저 넣음
        if (m_world && !m_world->add(user))
        {
            session->close();
            return;
        }

        m_cartridge->onUserEntered(user);
    }
} // namespace metaverse
