// 엔진 서버를 띄우고 realtime-net 클라이언트 프로세스로 게스트, 구글, 로그인 토큰 로그인, 계정 연동, 닉네임 설정,
// 로그아웃, 서버 종료를 확인함. 계정은 DB에 있으므로 METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀

#include "TestJwt.hpp"
#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/EngineServer.hpp"
#include "realtimenet/client/Client.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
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
        "network": { "console": { "level": "warning" } },
        "app": { "console": { "level": "warning" } }
    })";

    // 적지 않은 항목은 realtime-net 기본값
    std::filesystem::path writeConfig(const std::string &name, const std::string &network)
    {
        const auto path = std::filesystem::temp_directory_path() / name;
        std::ofstream(path) << "{ \"network\": " << network << ", " << logSection << " }";
        return path;
    }

    std::filesystem::path writeServerConfig()
    {
        return writeConfig("metaverse-engine-test-server.json", R"({
            "transport": "websocket", "port": )" + std::to_string(port) +
                                                                    R"(,
            "session": { "resumeTimeoutSeconds": 0 },
            "closeTimeoutSeconds": 1, "statsIntervalSeconds": 0, "maxConnections": 100
        })");
    }

    std::filesystem::path writeClientConfig()
    {
        return writeConfig("metaverse-engine-test-client.json", R"({
            "transport": "websocket", "port": )" + std::to_string(port) +
                                                                    R"(,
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

        // event가 occurrence번째 나올 때까지 기다림
        bool waitFor(const std::string &event, int occurrence = 1) const
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

            while (std::chrono::steady_clock::now() < deadline)
            {
                int count = 0;

                for (const std::string &e : getEvents())
                {
                    if (e == event && ++count == occurrence)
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

    const std::string googleClientId = "test-client.apps.googleusercontent.com";

    // 명령줄로 받은 단계를 차례로 실행하고 결과를 한 줄씩 출력함
    //   guest            새 게스트로 로그인        → login <결과> <userId> <방식> <닉네임 또는 -> <토큰 또는 ->
    //   token=<토큰>     로그인 토큰으로 로그인
    //   google=<토큰>    구글 ID 토큰으로 로그인
    //   nick=<닉네임>    닉네임 설정              → nick <결과>
    //   link=<토큰>      구글 계정 연동            → link <결과>
    //   stay             끝까지 하고 서버가 끊을 때까지 남음
    class TestClient : public realtimenet::Client
    {
    public:
        TestClient(std::string configPath, std::deque<std::string> steps)
            : Client(std::move(configPath), metaverse::makeProtocolVersion(contentProtocolVersion)),
              m_steps(std::move(steps))
        {
            registerHandler<metaverse::s2c::LoginResult>([this](const metaverse::s2c::LoginResult &packet) {
                print("login " + std::to_string(static_cast<int>(packet.result)) + ' ' + std::to_string(packet.userId) +
                      ' ' + std::to_string(static_cast<int>(packet.provider)) + ' ' + orDash(packet.nickname) + ' ' +
                      orDash(packet.loginToken));
                packet.result == metaverse::LoginResult::Ok ? next() : finish();
            });
            registerHandler<metaverse::s2c::SetNicknameResult>([this](const metaverse::s2c::SetNicknameResult &packet) {
                print("nick " + std::to_string(static_cast<int>(packet.result)));
                next();
            });
            registerHandler<metaverse::s2c::LinkAccountResult>([this](const metaverse::s2c::LinkAccountResult &packet) {
                print("link " + std::to_string(static_cast<int>(packet.result)));
                next();
            });
        }

        bool connected = false;

    protected:
        void onConnected() override
        {
            connected = true;
            next();
        }

        void onDisconnected(const realtimenet::DisconnectInfo &) override
        {
            quit();
        }

    private:
        static std::string orDash(const std::string &text)
        {
            return text.empty() ? "-" : text;
        }

        static void print(const std::string &line)
        {
            std::cout << line << std::endl;
        }

        void next()
        {
            if (m_steps.empty())
            {
                finish();
                return;
            }

            const std::string step = m_steps.front();
            m_steps.pop_front();
            const std::size_t equals = step.find('=');
            const std::string name = step.substr(0, equals);
            const std::string value = equals == std::string::npos ? "" : step.substr(equals + 1);

            if (name == "guest")
            {
                send(metaverse::c2s::GuestLogin());
            }
            else if (name == "token")
            {
                send(metaverse::c2s::TokenLogin(value));
            }
            else if (name == "google")
            {
                send(metaverse::c2s::SocialLogin(metaverse::AuthProvider::Google, value));
            }
            else if (name == "nick")
            {
                send(metaverse::c2s::SetNickname(value));
            }
            else if (name == "link")
            {
                send(metaverse::c2s::LinkAccount(metaverse::AuthProvider::Google, value));
            }
            else if (name == "stay")
            {
                m_stay = true;
                next();
            }
        }

        void finish()
        {
            if (!m_stay)
            {
                quit();
            }
        }

    private:
        std::deque<std::string> m_steps;
        bool m_stay = false;
    };

    constexpr int exitConnectFailed = 1;

    std::string quote(const std::string &text)
    {
        return '"' + text + '"';
    }

    // 클라이언트 프로세스를 띄우고 출력을 줄 단위로 돌려줌. 서버가 아직 열리지 않았으면 다시 시도함
    std::vector<std::string> runClient(const std::string &exe, const std::string &config,
                                       const std::vector<std::string> &steps)
    {
        std::string command = quote(exe) + " client " + quote(config);

        for (const std::string &step : steps)
        {
            command += ' ' + quote(step);
        }

#ifdef _WIN32
        command = quote(command);
#define popen _popen
#define pclose _pclose
#endif

        for (int attempt = 0; attempt < 50; ++attempt)
        {
            FILE *pipe = popen(command.c_str(), "r");
            std::string output;
            char buffer[4096];

            while (pipe && std::fgets(buffer, sizeof(buffer), pipe))
            {
                output += buffer;
            }

            int status = pipe ? pclose(pipe) : -1;
#ifndef _WIN32
            status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
            if (status != exitConnectFailed)
            {
                std::vector<std::string> lines;
                std::istringstream stream(output);

                for (std::string line; std::getline(stream, line);)
                {
                    lines.push_back(line);
                }

                return lines;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        return {};
    }

    std::vector<std::string> split(const std::string &line)
    {
        std::vector<std::string> parts;
        std::istringstream stream(line);

        for (std::string part; stream >> part;)
        {
            parts.push_back(part);
        }

        return parts;
    }

    struct Login
    {
        int result = -1;
        std::string userId;
        int provider = -1;
        std::string nickname;
        std::string loginToken;
    };

    // 출력의 login 줄
    Login loginOf(const std::vector<std::string> &lines)
    {
        for (const std::string &line : lines)
        {
            const auto parts = split(line);

            if (parts.size() == 6 && parts[0] == "login")
            {
                return Login{std::stoi(parts[1]), parts[2], std::stoi(parts[3]), parts[4] == "-" ? "" : parts[4],
                             parts[5] == "-" ? "" : parts[5]};
            }
        }

        return {};
    }

    // 출력에서 이 종류(nick, link)의 결과들
    std::vector<int> resultsOf(const std::vector<std::string> &lines, const std::string &kind)
    {
        std::vector<int> results;

        for (const std::string &line : lines)
        {
            const auto parts = split(line);

            if (parts.size() == 2 && parts[0] == kind)
            {
                results.push_back(std::stoi(parts[1]));
            }
        }

        return results;
    }

    int code(auto result)
    {
        return static_cast<int>(result);
    }

    // 실행마다 다른 닉네임. 이전 실행이 DB에 남긴 계정과 겹치지 않게 함
    std::string uniqueSuffix()
    {
        std::mt19937 random(std::random_device{}());
        return std::to_string(100000 + random() % 900000);
    }

    int runClientProcess(int argc, char *argv[])
    {
        std::deque<std::string> steps(argv + 3, argv + argc);
        TestClient client(argv[2], std::move(steps));
        const int result = client.run();
        return client.connected ? 0 : (result != 0 ? exitConnectFailed : 0);
    }
} // namespace

int main(int argc, char *argv[])
{
    if (argc >= 3 && std::string(argv[1]) == "client")
    {
        return runClientProcess(argc, argv);
    }

    const char *databaseUrl = std::getenv("METAVERSE_TEST_DATABASE_URL");

    if (!databaseUrl || !*databaseUrl)
    {
        std::cout << "skipped: METAVERSE_TEST_DATABASE_URL is not set\n";
        return 77;
    }

    const std::string exe = std::filesystem::absolute(argv[0]).string();
    const std::string serverConfig = writeServerConfig().string();
    const std::string clientConfig = writeClientConfig().string();
    const std::string suffix = uniqueSuffix();
    const testjwt::Signer google("test-key");

    auto ownedCartridge = std::make_unique<TestCartridge>();
    TestCartridge &cartridge = *ownedCartridge;
    metaverse::EngineServer server(serverConfig, std::move(ownedCartridge));
    CHECK(cartridge.waitFor("loaded"));
    CHECK(server.startAccountDatabase(databaseUrl));
    server.enableGoogleLoginWithKeys(googleClientId, nlohmann::json{{"keys", {google.jwk()}}}.dump());
    std::thread serverThread([&] { server.run(); });

    // 새 게스트: 닉네임 없이 로그인하고 로그인 토큰을 받음. 닉네임을 정하면 입장
    const std::string holmes = "h" + suffix;
    const auto first = runClient(exe, clientConfig, {"guest", "nick=" + holmes});
    const Login holmesLogin = loginOf(first);
    CHECK(holmesLogin.result == code(metaverse::LoginResult::Ok));
    CHECK(holmesLogin.provider == code(metaverse::AuthProvider::Guest));
    CHECK(holmesLogin.nickname.empty());
    CHECK(!holmesLogin.loginToken.empty());
    CHECK(resultsOf(first, "nick") == std::vector<int>{code(metaverse::SetNicknameResult::Ok)});
    CHECK(cartridge.waitFor("entered " + holmes + " users=1"));
    CHECK(cartridge.waitFor("left " + holmes + " loggedOut users=0"));

    // 같은 토큰으로 다시: 같은 계정, 정해 둔 닉네임으로 바로 입장. 서버가 멈출 때까지 남음
    std::vector<std::string> holmesStay;
    std::thread holmesThread(
        [&] { holmesStay = runClient(exe, clientConfig, {"token=" + holmesLogin.loginToken, "stay"}); });
    CHECK(cartridge.waitFor("entered " + holmes + " users=1", 2));

    cartridge.recordFromPost(std::this_thread::get_id());
    CHECK(cartridge.waitFor("posted elsewhere users=1"));

    // 같은 계정은 동시에 한 번만, 모르는 토큰은 거절
    CHECK(loginOf(runClient(exe, clientConfig, {"token=" + holmesLogin.loginToken})).result ==
          code(metaverse::LoginResult::AccountInUse));
    CHECK(loginOf(runClient(exe, clientConfig, {"token=unknown-token"})).result ==
          code(metaverse::LoginResult::InvalidToken));

    // 닉네임 규칙, 접속 중인 사람과 중복, 한 번만 정함
    const std::string watson = "w" + suffix;
    const auto nicknames = runClient(
        exe, clientConfig, {"guest", "nick= bad", "nick=" + holmes, "nick=" + watson, "nick=" + watson + "x"});
    CHECK(resultsOf(nicknames, "nick") ==
          (std::vector<int>{code(metaverse::SetNicknameResult::InvalidNickname),
                            code(metaverse::SetNicknameResult::NicknameTaken), code(metaverse::SetNicknameResult::Ok),
                            code(metaverse::SetNicknameResult::AlreadySet)}));
    CHECK(cartridge.waitFor("entered " + watson + " users=2"));
    CHECK(cartridge.waitFor("left " + watson + " loggedOut users=1"));

    // 접속하지 않은 계정의 닉네임과 중복은 DB가 막음
    CHECK(resultsOf(runClient(exe, clientConfig, {"guest", "nick=" + watson}), "nick") ==
          std::vector<int>{code(metaverse::SetNicknameResult::NicknameTaken)});

    // 구글 로그인: 처음이면 새 계정, 다시 하면 같은 계정. 로그인할 때마다 그 기기용 로그인 토큰을 줌
    const std::string googleToken = google.sign(testjwt::googlePayload(googleClientId, "google-" + suffix));
    const Login googleFirst = loginOf(runClient(exe, clientConfig, {"google=" + googleToken}));
    CHECK(googleFirst.result == code(metaverse::LoginResult::Ok));
    CHECK(googleFirst.provider == code(metaverse::AuthProvider::Google));
    CHECK(!googleFirst.loginToken.empty());
    const Login googleAgain = loginOf(runClient(exe, clientConfig, {"google=" + googleToken}));
    CHECK(googleAgain.userId == googleFirst.userId);
    CHECK(googleAgain.loginToken != googleFirst.loginToken);

    // 로그인 토큰으로 다시: 같은 계정, 토큰은 새로 주지 않음
    const Login googleByToken = loginOf(runClient(exe, clientConfig, {"token=" + googleFirst.loginToken}));
    CHECK(googleByToken.userId == googleFirst.userId);
    CHECK(googleByToken.provider == code(metaverse::AuthProvider::Google));
    CHECK(googleByToken.loginToken.empty());

    nlohmann::json otherAudience = testjwt::googlePayload("someone-else", "google-" + suffix);
    CHECK(loginOf(runClient(exe, clientConfig, {"google=" + google.sign(otherAudience)})).result ==
          code(metaverse::LoginResult::InvalidToken));

    // 게스트에 구글 연동: 게스트 계정이 구글 계정으로 바뀜. 그 뒤 구글 로그인도, 전에 받은 로그인 토큰도 이 계정으로
    // 들어옴. 다시 연동하거나(이미 게스트가 아님) 남의 구글 계정이면 거절
    const std::string linkedToken = google.sign(testjwt::googlePayload(googleClientId, "linked-" + suffix));
    const auto linking =
        runClient(exe, clientConfig,
                  {"guest", "link=" + google.sign(otherAudience), "link=" + linkedToken, "link=" + linkedToken});
    const Login guest = loginOf(linking);
    CHECK(resultsOf(linking, "link") ==
          (std::vector<int>{code(metaverse::LinkAccountResult::InvalidToken), code(metaverse::LinkAccountResult::Ok),
                            code(metaverse::LinkAccountResult::NotGuest)}));
    CHECK(loginOf(runClient(exe, clientConfig, {"google=" + linkedToken})).userId == guest.userId);
    const Login linkedByToken = loginOf(runClient(exe, clientConfig, {"token=" + guest.loginToken}));
    CHECK(linkedByToken.userId == guest.userId);
    CHECK(linkedByToken.provider == code(metaverse::AuthProvider::Google));
    // 구글로 만든 계정은 게스트가 아니므로 다른 구글 계정으로 바꾸지 못함
    CHECK(resultsOf(runClient(exe, clientConfig, {"google=" + googleToken, "link=" + linkedToken}), "link") ==
          std::vector<int>{code(metaverse::LinkAccountResult::NotGuest)});
    CHECK(resultsOf(runClient(exe, clientConfig, {"guest", "link=" + linkedToken}), "link") ==
          std::vector<int>{code(metaverse::LinkAccountResult::AccountInUse)});

    server.stop();
    serverThread.join();
    holmesThread.join();

    std::filesystem::remove(serverConfig);
    std::filesystem::remove(clientConfig);
    CHECK(loginOf(holmesStay).userId == holmesLogin.userId);
    CHECK(loginOf(holmesStay).nickname == holmes);
    CHECK(cartridge.waitFor("left " + holmes + " other users=0"));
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
