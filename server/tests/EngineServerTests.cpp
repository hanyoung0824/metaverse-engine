// 엔진 서버를 띄우고 realtime-net 클라이언트 프로세스로 로그인, 닉네임 규칙, 로그아웃, 서버 종료를 확인함

#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/EngineServer.hpp"
#include "realtimenet/client/Client.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace
{
    int failures = 0;

    void check(bool condition, const char *expression, int line)
    {
        if (!condition)
        {
            std::cerr << "FAILED line " << line << ": " << expression << '\n';
            ++failures;
        }
    }

#define CHECK(expression) check((expression), #expression, __LINE__)

    constexpr std::uint8_t contentProtocolVersion = 1;
    constexpr unsigned short port = 23517;

    const char *logSection = R"("log": {
        "engine": { "console": { "level": "warning" } },
        "app": { "console": { "level": "warning" } }
    })";

    std::filesystem::path writeConfig(const std::string &name, const std::string &engine)
    {
        const auto path = std::filesystem::temp_directory_path() / name;
        std::ofstream(path) << "{ \"engine\": " << engine << ", " << logSection << " }";
        return path;
    }

    std::filesystem::path writeServerConfig()
    {
        return writeConfig("metaverse-engine-test-server.json", R"({
            "transport": "websocket", "port": )" + std::to_string(port) + R"(,
            "heartbeat": { "intervalSeconds": 10, "timeoutSeconds": 30 },
            "session": { "resumeTimeoutSeconds": 0 },
            "closeTimeoutSeconds": 1, "sendQueueLimitKB": 1024,
            "receiveLimit": { "packetsPerSecond": 100 },
            "statsIntervalSeconds": 0, "loginTimeoutSeconds": 30, "maxConnections": 100
        })");
    }

    std::filesystem::path writeClientConfig()
    {
        return writeConfig("metaverse-engine-test-client.json", R"({
            "transport": "websocket", "host": "127.0.0.1", "port": )" + std::to_string(port) + R"(,
            "closeTimeoutSeconds": 1, "connectTimeoutSeconds": 2,
            "reconnectMaxDelaySeconds": 0, "tickIntervalMs": 10
        })");
    }

    // 훅이 불린 순서를 남김. 서버 스레드에서 쓰고 테스트 스레드에서 읽음
    class TestCartridge : public metaverse::Cartridge
    {
    public:
        std::string_view getName() const override
        {
            return "test";
        }

        std::uint8_t getProtocolVersion() const override
        {
            return contentProtocolVersion;
        }

        void onLoad(metaverse::EngineServer &engine) override
        {
            m_engine = &engine;
            record("loaded");
        }

        std::vector<std::string> getEvents() const
        {
            std::lock_guard lock(m_mutex);
            return m_events;
        }

        // 다른 스레드에서 post()로 넘긴 일이 네트워크 스레드에서 실행되는지 확인할 때 씀
        void recordFromPost(std::thread::id caller)
        {
            m_engine->post([this, caller] {
                record(std::string("posted ") + (std::this_thread::get_id() != caller ? "elsewhere" : "same thread") +
                       " users=" + std::to_string(m_engine->getUsers().size()));
            });
        }

        bool waitFor(const std::string &event) const
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

            while (std::chrono::steady_clock::now() < deadline)
            {
                for (const std::string &e : getEvents())
                {
                    if (e == event)
                    {
                        return true;
                    }
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }

            return false;
        }

        void onUserEntered(const std::shared_ptr<metaverse::User> &user) override
        {
            record("entered " + user->getNickname() + " users=" + std::to_string(m_engine->getUsers().size()));
        }

        void onUserLeft(const std::shared_ptr<metaverse::User> &user, realtimenet::SessionEndReason reason) override
        {
            const bool loggedOut = reason == realtimenet::SessionEndReason::LoggedOut;
            record("left " + user->getNickname() + (loggedOut ? " loggedOut" : " other") +
                   " users=" + std::to_string(m_engine->getUsers().size()));
        }

        void onServerStopped() override
        {
            record("stopped");
        }

    private:
        void record(std::string event)
        {
            std::lock_guard lock(m_mutex);
            m_events.push_back(std::move(event));
        }

    private:
        metaverse::EngineServer *m_engine = nullptr;
        mutable std::mutex m_mutex;
        std::vector<std::string> m_events;
    };

    // 접속하면 로그인을 보내고 결과를 받음. stayAfterLogin이면 서버가 끊을 때까지 남아 있음
    class TestClient : public realtimenet::Client
    {
    public:
        TestClient(std::string configPath, std::string nickname, bool stayAfterLogin)
            : Client(std::move(configPath), metaverse::makeProtocolVersion(contentProtocolVersion)),
              m_nickname(std::move(nickname)), m_stayAfterLogin(stayAfterLogin)
        {
            registerHandler<metaverse::s2c::LoginResult>([this](const metaverse::s2c::LoginResult &packet) {
                result = static_cast<int>(packet.result);

                if (!m_stayAfterLogin)
                {
                    quit();
                }
            });
        }

        int result = -1;

    protected:
        void onConnected() override
        {
            send(metaverse::c2s::Login(m_nickname));
        }

        void onDisconnected(const realtimenet::DisconnectInfo &) override
        {
            quit();
        }

    private:
        std::string m_nickname;
        bool m_stayAfterLogin;
    };

    // 클라이언트 프로세스의 종료 코드
    constexpr int exitConnectFailed = 1;
    constexpr int exitNoResult = 2;
    constexpr int exitResultBase = 10;

    // 로그가 프로세스마다 하나라 클라이언트는 따로 띄움: <exe> client <config> <nickname> [stay]
    int runClientProcess(const std::string &config, const std::string &nickname, bool stay)
    {
        TestClient client(config, nickname, stay);

        if (client.run() != 0)
        {
            return exitConnectFailed;
        }

        return client.result < 0 ? exitNoResult : exitResultBase + client.result;
    }

    std::string quote(const std::string &text)
    {
        return '"' + text + '"';
    }

    // 클라이언트 프로세스를 띄우고 끝날 때까지 기다림. 서버가 아직 열리지 않았으면 다시 시도함
    int spawnClient(const std::string &exe, const std::string &config, const std::string &nickname,
                    bool stay = false)
    {
        std::string command = quote(exe) + " client " + quote(config) + ' ' + quote(nickname);

        if (stay)
        {
            command += " stay";
        }

#ifdef _WIN32
        // cmd /c는 바깥 따옴표를 벗기므로 한 번 더 감쌈
        command = quote(command);
#endif

        for (int attempt = 0; attempt < 50; ++attempt)
        {
            int status = std::system(command.c_str());
#ifndef _WIN32
            status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
            if (status != exitConnectFailed)
            {
                return status;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        return exitConnectFailed;
    }

    int expected(metaverse::LoginResult result)
    {
        return exitResultBase + static_cast<int>(result);
    }
} // namespace

int main(int argc, char *argv[])
{
    if (argc >= 4 && std::string(argv[1]) == "client")
    {
        return runClientProcess(argv[2], argv[3], argc >= 5 && std::string(argv[4]) == "stay");
    }

    const std::string exe = std::filesystem::absolute(argv[0]).string();
    const std::string serverConfig = writeServerConfig().string();
    const std::string clientConfig = writeClientConfig().string();

    auto ownedCartridge = std::make_unique<TestCartridge>();
    TestCartridge &cartridge = *ownedCartridge;
    metaverse::EngineServer server(serverConfig, std::move(ownedCartridge));
    CHECK(cartridge.waitFor("loaded"));
    std::thread serverThread([&] { server.run(); });

    // 서버가 멈출 때까지 남아 있는 사용자
    int holmesExit = -1;
    std::thread holmesThread([&] { holmesExit = spawnClient(exe, clientConfig, "holmes", true); });
    CHECK(cartridge.waitFor("entered holmes users=1"));

    cartridge.recordFromPost(std::this_thread::get_id());
    CHECK(cartridge.waitFor("posted elsewhere users=1"));

    CHECK(spawnClient(exe, clientConfig, "holmes") == expected(metaverse::LoginResult::NicknameTaken));
    CHECK(spawnClient(exe, clientConfig, " holmes") == expected(metaverse::LoginResult::InvalidNickname));
    CHECK(spawnClient(exe, clientConfig, "왓슨") == expected(metaverse::LoginResult::Ok));
    CHECK(cartridge.waitFor("entered 왓슨 users=2"));
    CHECK(cartridge.waitFor("left 왓슨 loggedOut users=1"));

    server.stop();
    serverThread.join();
    holmesThread.join();

    std::filesystem::remove(serverConfig);
    std::filesystem::remove(clientConfig);
    CHECK(holmesExit == expected(metaverse::LoginResult::Ok));
    CHECK(cartridge.waitFor("left holmes other users=0"));
    CHECK(cartridge.getEvents().back() == "stopped");

    if (failures != 0)
    {
        for (const std::string &event : cartridge.getEvents())
        {
            std::cerr << "event: " << event << '\n';
        }
    }
    else
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
