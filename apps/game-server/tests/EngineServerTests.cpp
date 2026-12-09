// 엔진 서버를 띄우고 realtime-net 클라이언트 프로세스로 입장권 로그인, 닉네임 설정, 로그아웃, 서버 종료를 확인함
// 입장권은 로그인 API 서버 대신 DB에 바로 만듦. 계정은 DB에 있으므로 METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀

#include "Accounts.hpp"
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

    // 명령줄로 받은 단계를 차례로 실행하고 결과를 한 줄씩 출력함
    //   ticket=<입장권>  입장권으로 로그인         → login <결과> <userId> <방식> <닉네임 또는 ->
    //   replace=<입장권> 같은 계정의 기존 세션을 끝내고 로그인 → login …
    //   nick=<닉네임>    닉네임 설정              → nick <결과>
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
                      ' ' + std::to_string(static_cast<int>(packet.provider)) + ' ' + orDash(packet.nickname));
                packet.result == metaverse::LoginResult::Ok ? next() : finish();
            });
            registerHandler<metaverse::s2c::SetNicknameResult>([this](const metaverse::s2c::SetNicknameResult &packet) {
                print("nick " + std::to_string(static_cast<int>(packet.result)));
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

            if (name == "ticket" || name == "replace")
            {
                send(metaverse::c2s::TicketLogin(value, name == "replace"));
            }
            else if (name == "nick")
            {
                send(metaverse::c2s::SetNickname(value));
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
    };

    // 출력의 login 줄
    Login loginOf(const std::vector<std::string> &lines)
    {
        for (const std::string &line : lines)
        {
            const auto parts = split(line);

            if (parts.size() == 5 && parts[0] == "login")
            {
                return Login{std::stoi(parts[1]), parts[2], std::stoi(parts[3]), parts[4] == "-" ? "" : parts[4]};
            }
        }

        return {};
    }

    // 출력에서 이 종류(nick)의 결과들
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

    // 로그인 API 서버가 하는 일을 대신함. 계정을 만들고 그 계정의 입장권을 줌
    class Tickets
    {
    public:
        explicit Tickets(const std::string &url) : m_connection(url) {}

        metaverse::UserId newGuest()
        {
            return newAccount(metaverse::AuthProvider::Guest, "engine-test-" + std::to_string(++m_count));
        }

        metaverse::UserId newGoogle(const std::string &subject)
        {
            return newAccount(metaverse::AuthProvider::Google, subject);
        }

        // 로그인 API 서버의 issueTicket과 같음. 입장권 값은 아무 문자열이어도 되고 DB에는 해시만 둠
        std::string issue(metaverse::UserId userId, std::chrono::seconds lifetime = std::chrono::seconds(60))
        {
            const std::string ticket = "ticket-" + std::to_string(userId) + '-' + std::to_string(++m_count) + '-' +
                                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
            pqxx::work work(m_connection);
            work.exec(
                "INSERT INTO login_tickets (ticket_hash, account_id, expires_at) "
                "VALUES ($1, $2, now() + make_interval(secs => $3))",
                pqxx::params{metaverse::accounts::hashToken(ticket), userId, static_cast<double>(lifetime.count())});
            work.commit();
            return ticket;
        }

    private:
        metaverse::UserId newAccount(metaverse::AuthProvider provider, const std::string &subject)
        {
            pqxx::work work(m_connection);
            const auto userId = work.query_value<metaverse::UserId>(
                "INSERT INTO accounts (provider, subject) VALUES ($1, $2) RETURNING account_id",
                pqxx::params{static_cast<std::int16_t>(provider),
                             subject + '-' +
                                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())});
            work.commit();
            return userId;
        }

        pqxx::connection m_connection;
        int m_count = 0;
    };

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
    Tickets tickets(databaseUrl);

    auto ownedCartridge = std::make_unique<TestCartridge>();
    TestCartridge &cartridge = *ownedCartridge;
    metaverse::EngineServer server(serverConfig, std::move(ownedCartridge));
    CHECK(cartridge.waitFor("loaded"));
    CHECK(server.startAccountDatabase(databaseUrl));
    std::thread serverThread([&] { server.run(); });

    // 새 게스트: 닉네임 없이 로그인함. 닉네임을 정하면 입장
    const std::string holmes = "h" + suffix;
    const metaverse::UserId holmesId = tickets.newGuest();
    const std::string firstTicket = tickets.issue(holmesId);
    const auto first = runClient(exe, clientConfig, {"ticket=" + firstTicket, "nick=" + holmes});
    const Login holmesLogin = loginOf(first);
    CHECK(holmesLogin.result == code(metaverse::LoginResult::Ok));
    CHECK(holmesLogin.userId == std::to_string(holmesId));
    CHECK(holmesLogin.provider == code(metaverse::AuthProvider::Guest));
    CHECK(holmesLogin.nickname.empty());
    CHECK(resultsOf(first, "nick") == std::vector<int>{code(metaverse::SetNicknameResult::Ok)});
    CHECK(cartridge.waitFor("entered " + holmes + " users=1"));
    CHECK(cartridge.waitFor("left " + holmes + " loggedOut users=0"));

    // 입장권은 한 번만, 기한 안에만, 아는 것만 쓸 수 있음
    CHECK(loginOf(runClient(exe, clientConfig, {"ticket=" + firstTicket})).result ==
          code(metaverse::LoginResult::InvalidTicket));
    CHECK(
        loginOf(runClient(exe, clientConfig, {"ticket=" + tickets.issue(holmesId, std::chrono::seconds(0))})).result ==
        code(metaverse::LoginResult::InvalidTicket));
    CHECK(loginOf(runClient(exe, clientConfig, {"ticket=unknown"})).result ==
          code(metaverse::LoginResult::InvalidTicket));

    // 새 입장권으로 다시: 같은 계정, 정해 둔 닉네임으로 바로 입장. 서버가 멈출 때까지 남음
    std::vector<std::string> holmesStay;
    const std::string stayTicket = tickets.issue(holmesId);
    std::thread holmesThread([&] { holmesStay = runClient(exe, clientConfig, {"ticket=" + stayTicket, "stay"}); });
    CHECK(cartridge.waitFor("entered " + holmes + " users=1", 2));

    cartridge.recordFromPost(std::this_thread::get_id());
    CHECK(cartridge.waitFor("posted elsewhere users=1"));

    // 같은 계정은 동시에 한 번만
    CHECK(loginOf(runClient(exe, clientConfig, {"ticket=" + tickets.issue(holmesId)})).result ==
          code(metaverse::LoginResult::AccountInUse));

    // 닉네임 규칙, 접속 중인 사람과 중복, 한 번만 정함
    const std::string watson = "w" + suffix;
    const auto nicknames = runClient(exe, clientConfig,
                                     {"ticket=" + tickets.issue(tickets.newGuest()), "nick= bad", "nick=" + holmes,
                                      "nick=" + watson, "nick=" + watson + "x"});
    CHECK(resultsOf(nicknames, "nick") ==
          (std::vector<int>{code(metaverse::SetNicknameResult::InvalidNickname),
                            code(metaverse::SetNicknameResult::NicknameTaken), code(metaverse::SetNicknameResult::Ok),
                            code(metaverse::SetNicknameResult::AlreadySet)}));
    CHECK(cartridge.waitFor("entered " + watson + " users=2"));
    CHECK(cartridge.waitFor("left " + watson + " loggedOut users=1"));

    // 접속하지 않은 계정의 닉네임과 중복은 DB가 막음
    CHECK(resultsOf(runClient(exe, clientConfig, {"ticket=" + tickets.issue(tickets.newGuest()), "nick=" + watson}),
                    "nick") == std::vector<int>{code(metaverse::SetNicknameResult::NicknameTaken)});

    // 소셜 계정은 로그인 방식을 알려 줌
    const metaverse::UserId googleId = tickets.newGoogle("engine-google-" + suffix);
    const Login googleLogin = loginOf(runClient(exe, clientConfig, {"ticket=" + tickets.issue(googleId)}));
    CHECK(googleLogin.userId == std::to_string(googleId));
    CHECK(googleLogin.provider == code(metaverse::AuthProvider::Google));

    // 같은 계정이 접속해 있어도 replaceExisting이면 기존 세션을 끝내고(그쪽은 Kicked) 들어감
    const metaverse::UserId moriartyId = tickets.newGuest();
    const std::string moriarty = "m" + suffix;
    std::thread moriartyThread(
        [&] { runClient(exe, clientConfig, {"ticket=" + tickets.issue(moriartyId), "nick=" + moriarty, "stay"}); });
    CHECK(cartridge.waitFor("entered " + moriarty + " users=2"));
    const Login replaced = loginOf(runClient(exe, clientConfig, {"replace=" + tickets.issue(moriartyId)}));
    CHECK(replaced.result == code(metaverse::LoginResult::Ok));
    CHECK(replaced.nickname == moriarty);
    moriartyThread.join();
    CHECK(cartridge.waitFor("left " + moriarty + " other users=1"));
    CHECK(cartridge.waitFor("left " + moriarty + " loggedOut users=1"));

    server.stop();
    serverThread.join();
    holmesThread.join();

    std::filesystem::remove(serverConfig);
    std::filesystem::remove(clientConfig);
    CHECK(loginOf(holmesStay).userId == std::to_string(holmesId));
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
