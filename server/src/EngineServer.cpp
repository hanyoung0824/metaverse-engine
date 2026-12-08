#include "metaverse/server/EngineServer.hpp"

#include "realtimenet/network/Connection.hpp"
#include "realtimenet/utility/Log.hpp"

#include <utility>

namespace metaverse
{
    EngineServer::EngineServer(std::string configPath, std::unique_ptr<Cartridge> cartridge)
        : Server(std::move(configPath), makeProtocolVersion(cartridge->getProtocolVersion())),
          m_cartridge(std::move(cartridge))
    {
        registerConnectionHandler<c2s::Login>(
            [this](const auto &connection, const c2s::Login &packet) { handleLogin(connection, packet); });
        m_cartridge->onLoad(*this);
    }

    void EngineServer::onStart()
    {
        realtimenet::logInfo("Cartridge loaded: ", m_cartridge->getName(), " (protocol ",
                             static_cast<int>(m_cartridge->getProtocolVersion()), ")");
    }

    void EngineServer::onStop()
    {
        m_database.stop();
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
        std::shared_ptr<User> user = m_users.find(session->getId());

        if (!user)
        {
            return;
        }

        m_users.remove(user->getId());
        realtimenet::logInfo(user->getNickname(), " left");
        m_cartridge->onUserLeft(user, reason);
    }

    void EngineServer::handleLogin(const std::shared_ptr<realtimenet::Connection> &connection,
                                   const c2s::Login &packet)
    {
        LoginResult result = LoginResult::Ok;

        if (findSession(connection))
        {
            result = LoginResult::AlreadyLoggedIn;
        }
        else if (!isValidNickname(packet.nickname))
        {
            result = LoginResult::InvalidNickname;
        }
        else if (m_users.isNicknameTaken(packet.nickname))
        {
            result = LoginResult::NicknameTaken;
        }

        if (result != LoginResult::Ok)
        {
            connection->send(s2c::LoginResult(result, ""));
            return;
        }

        std::shared_ptr<realtimenet::Session> session = startSession(connection);

        if (!session)
        {
            return;
        }

        std::shared_ptr<User> user = m_users.add(session, packet.nickname);

        // 닉네임과 세션 중복은 위에서 걸렀으므로 실패하지 않음
        if (!user)
        {
            session->close();
            return;
        }

        realtimenet::logInfo(connection->getAddress(), " entered as ", user->getNickname());
        user->send(s2c::LoginResult(LoginResult::Ok, user->getNickname()));
        m_cartridge->onUserEntered(user);
    }
} // namespace metaverse
