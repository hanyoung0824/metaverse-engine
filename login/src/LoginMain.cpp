// 로그인 서버 실행 파일 metaverse_login의 main()
// 사용법: metaverse_login [config]   (기본값: 실행 파일 옆의 login-config.jsonc)
//
// 설정 파일의 최상위 항목 (모르는 키가 있으면 오타로 보고 시작하지 않음)
//   "listen": { "address": "127.0.0.1", "port": 8080 }   웹 서버(개발 중에는 Vite)가 /auth를 이 주소로 넘겨 줌
//   "database": { "account": ... }   계정 DB 접속 문자열. 환경 변수 ACCOUNT_DATABASE_URL이 있으면 그 값이 우선
//   "auth": { "google": { "clientId": ... } }   있으면 구글 로그인을 받음. 구글 클라우드 콘솔의 OAuth 웹 클라이언트 ID
//   "cookie": { "secure": false }   HTTPS로 서비스하면 true
//   "ticketLifetimeSeconds": 60   게임 서버 입장권을 쓸 수 있는 시간
//   "log": realtime-net과 같은 형식

#include "LoginServer.hpp"
#include "realtimenet/utility/ConfigPath.hpp"
#include "realtimenet/utility/JsonConfig.hpp"
#include "realtimenet/utility/LogSettings.hpp"
#include "realtimenet/utility/Logger.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>
#include <nlohmann/json.hpp>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <optional>
#include <thread>

namespace
{
    struct Settings
    {
        metaverse::LoginSettings login;
        realtimenet::LogSettings log;
    };

    // 틀리면 std::runtime_error
    std::optional<Settings> readSettings(const std::filesystem::path &path)
    {
        const nlohmann::json config = realtimenet::loadJsonFile(path);

        if (!config.is_object())
        {
            throw std::runtime_error("must be an object");
        }

        for (const auto &[key, value] : config.items())
        {
            if (key != "listen" && key != "database" && key != "auth" && key != "cookie" &&
                key != "ticketLifetimeSeconds" && key != "log")
            {
                throw std::runtime_error("unknown key \"" + key + "\"");
            }
        }

        Settings settings;
        metaverse::LoginSettings &login = settings.login;
        const nlohmann::json empty = nlohmann::json::object();

        // 없으면 기본값. 있으면 형식이 맞아야 함
        const auto section = [&](const char *name) -> const nlohmann::json & {
            const auto found = config.find(name);
            return found == config.end() ? empty : *found;
        };

        const nlohmann::json &listen = section("listen");
        login.address = listen.value("address", login.address);
        login.port = listen.value("port", login.port);
        login.accountDatabaseUrl = section("database").value("account", "");
        login.googleClientId = section("auth").value("google", empty).value("clientId", "");
        login.secureCookie = section("cookie").value("secure", false);
        login.ticketLifetime = std::chrono::seconds(config.value("ticketLifetimeSeconds", 60));

        if (login.ticketLifetime.count() <= 0)
        {
            throw std::runtime_error("\"ticketLifetimeSeconds\" must be positive");
        }

        if (const char *url = std::getenv("ACCOUNT_DATABASE_URL"); url && *url)
        {
            login.accountDatabaseUrl = url;
        }

        settings.log = realtimenet::LogSettings::fromJson(config);
        return settings;
    }
} // namespace

int main(int argc, char *argv[])
{
    const std::filesystem::path configPath =
        realtimenet::resolveConfigPath(argc > 1 ? argv[1] : "", "login-config.jsonc");
    std::optional<Settings> settings;

    try
    {
        settings = readSettings(configPath);
    }
    catch (const std::exception &e)
    {
        std::cerr << "config " << configPath.string() << ": " << e.what() << '\n';
        return 1;
    }

    realtimenet::Logger::installTerminateHandler();
    const realtimenet::ScopedLogging logging(settings->log);

    if (!logging.isStarted())
    {
        return 1;
    }

    metaverse::LoginServer server(settings->login);

    if (!server.start())
    {
        return 1;
    }

    // Ctrl+C, SIGTERM으로 멈춤
    boost::asio::io_context signals;
    boost::asio::signal_set set(signals, SIGINT, SIGTERM);
    set.async_wait([&](const boost::system::error_code &, int) { server.stop(); });
    std::thread signalThread([&] { signals.run(); });

    server.run();

    signals.stop();
    signalThread.join();
    return 0;
}
