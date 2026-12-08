#include "HelloClient.hpp"

#include <iostream>
#include <iterator>
#include <utility>

HelloClient::HelloClient(std::string configPath)
    : Client(std::move(configPath), metaverse::makeProtocolVersion(hello::protocolVersion))
{
    registerHandler<metaverse::s2c::LoginResult>(
        [this](const metaverse::s2c::LoginResult &packet) { handleLoginResult(packet); });
    registerHandler<hello::s2c::Said>([this](const hello::s2c::Said &packet) { handleSaid(packet); });
}

HelloClient::~HelloClient()
{
    // 빈 줄이나 입력 끝을 받아 quit()한 뒤라 입력 스레드는 이미 끝남
    if (m_inputThread.joinable())
    {
        m_inputThread.join();
    }
}

void HelloClient::onUpdate()
{
    for (const std::string &line : takeInputLines())
    {
        if (line.empty())
        {
            m_quitting = true;
            quit();
            return;
        }

        handleInputLine(line);
    }
}

void HelloClient::onConnected()
{
    if (m_inputThread.joinable())
    {
        return;
    }

    std::cout << "Connected. Enter your nickname (empty line to quit):\n" << std::flush;
    m_inputThread = std::thread([this] { readInput(); });
}

void HelloClient::readInput()
{
    std::string line;

    while (std::getline(std::cin, line))
    {
        const bool done = line.empty();
        {
            const std::lock_guard lock(m_inputMutex);
            m_inputLines.push_back(std::move(line));
        }

        if (done)
        {
            return;
        }
    }

    const std::lock_guard lock(m_inputMutex);
    m_inputLines.emplace_back();
}

std::vector<std::string> HelloClient::takeInputLines()
{
    const std::lock_guard lock(m_inputMutex);
    std::vector<std::string> lines(std::make_move_iterator(m_inputLines.begin()),
                                   std::make_move_iterator(m_inputLines.end()));
    m_inputLines.clear();
    return lines;
}

void HelloClient::handleInputLine(const std::string &line)
{
    if (!isConnected())
    {
        std::cerr << "Not connected\n";
        return;
    }

    // 서버가 같은 규칙으로 검사하므로 보내기 전에 걸러 냄
    if (m_nickname.empty())
    {
        if (!metaverse::isValidNickname(line))
        {
            std::cerr << "Invalid nickname (" << metaverse::minNicknameLength << " to " << metaverse::maxNicknameLength
                      << " characters, no leading or trailing spaces)\n";
            return;
        }

        send(metaverse::c2s::Login(line));
        return;
    }

    const hello::c2s::Say packet(line);

    if (!packet.validate())
    {
        std::cerr << "Message too long (max " << hello::maxTextLength << " bytes)\n";
        return;
    }

    send(packet);
}

void HelloClient::onDisconnected(const realtimenet::DisconnectInfo &info)
{
    if (m_quitting)
    {
        return;
    }

    std::cout << "Disconnected from server";

    if (info.reason)
    {
        std::cout << " (" << realtimenet::toString(*info.reason) << ')';
    }

    std::cout << (info.willReconnect ? ", reconnecting...\n" : ", press Enter to exit\n") << std::flush;
}

void HelloClient::onSessionResumed()
{
    std::cout << "Reconnected\n" << std::flush;
}

void HelloClient::onSessionLost()
{
    m_nickname.clear();
    std::cout << "Reconnected, but the session has ended. Enter your nickname:\n" << std::flush;
}

void HelloClient::handleLoginResult(const metaverse::s2c::LoginResult &packet)
{
    switch (packet.result)
    {
        case metaverse::LoginResult::Ok:
            m_nickname = packet.nickname;
            std::cout << "Logged in as " << m_nickname << " (empty line to quit)\n" << std::flush;
            return;
        case metaverse::LoginResult::InvalidNickname:
            std::cout << "Invalid nickname.";
            break;
        case metaverse::LoginResult::NicknameTaken:
            std::cout << "Nickname is already in use.";
            break;
        case metaverse::LoginResult::AlreadyLoggedIn:
            std::cout << "Already logged in.\n" << std::flush;
            return;
    }

    std::cout << " Enter another nickname:\n" << std::flush;
}

void HelloClient::handleSaid(const hello::s2c::Said &packet)
{
    // sender가 비어 있으면 서버 알림
    if (packet.sender.empty())
    {
        std::cout << "* " << packet.text << '\n' << std::flush;
        return;
    }

    std::cout << '[' << packet.sender << "] " << packet.text << '\n' << std::flush;
}
