// 엔진 서버 실행 파일 metaverse_server의 main()
// 사용법: metaverse_server [config]   (기본값: 실행 파일 옆의 server-config.jsonc)
//
// 설정 파일의 최상위 항목 (모르는 키가 있으면 오타로 보고 시작하지 않음)
//   "cartridge": 불러올 카트리지. 이름이면 실행 파일 옆의 cartridges/<이름>/, 그 밖에는 설정 파일 기준 경로
//   "database": { "account": ... } 계정 DB 접속 문자열. 모든 게임이 같이 쓰는 계정 DB(개발용 metaverse_account_dev)
//               환경 변수 ACCOUNT_DATABASE_URL이 있으면 그 값이 우선
//               운영 서버처럼 비밀번호를 파일에 남기면 안 될 때는 환경 변수를 씀
//   "auth": { "google": { "clientId": ... } } 있으면 구글 로그인을 받음. 구글 클라우드 콘솔의 OAuth 웹 클라이언트 ID
//   "network", "log": realtime-net이 읽음

#include "CartridgeLibrary.hpp"
#include "metaverse/server/EngineServer.hpp"
#include "realtimenet/utility/ConfigPath.hpp"
#include "realtimenet/utility/JsonConfig.hpp"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace
{
    struct EngineSettings
    {
        std::filesystem::path cartridgePath;
        // 비어 있으면 DB 없이 실행 (로그인 불가)
        std::string accountDatabaseUrl;
        // 비어 있으면 구글 로그인을 받지 않음
        std::string googleClientId;
    };

    // 틀린 항목이 있으면 이유를 출력하고 nullopt
    std::optional<EngineSettings> readEngineSettings(const std::filesystem::path &configPath)
    {
        nlohmann::json config;

        try
        {
            config = realtimenet::loadJsonFile(configPath);
        }
        catch (const std::exception &e)
        {
            std::cerr << "config " << configPath.string() << ": " << e.what() << '\n';
            return std::nullopt;
        }

        if (!config.is_object())
        {
            std::cerr << "config: must be an object\n";
            return std::nullopt;
        }

        for (const auto &[key, value] : config.items())
        {
            if (key != "cartridge" && key != "database" && key != "network" && key != "log" && key != "auth")
            {
                std::cerr << "config: unknown key \"" << key << "\"\n";
                return std::nullopt;
            }
        }

        EngineSettings settings;

        const auto cartridge = config.find("cartridge");

        if (cartridge == config.end() || !cartridge->is_string() || cartridge->get<std::string>().empty())
        {
            std::cerr << "config: \"cartridge\" must be a cartridge name or a library path\n";
            return std::nullopt;
        }

        settings.cartridgePath = metaverse::resolveCartridgePath(cartridge->get<std::string>(), configPath);

        if (const auto auth = config.find("auth"); auth != config.end())
        {
            const nlohmann::json empty = nlohmann::json::object();
            const nlohmann::json &google = auth->is_object() && auth->contains("google") ? (*auth)["google"] : empty;
            const auto clientId = google.is_object() ? google.find("clientId") : google.end();

            if (!auth->is_object() || auth->size() != (auth->contains("google") ? 1u : 0u) || !google.is_object() ||
                google.size() != (clientId != google.end() ? 1u : 0u) ||
                (clientId != google.end() && !clientId->is_string()))
            {
                std::cerr << "config: \"auth\" must look like { \"google\": { \"clientId\": \"...\" } }\n";
                return std::nullopt;
            }

            if (clientId != google.end())
            {
                settings.googleClientId = clientId->get<std::string>();
            }
        }

        const auto database = config.find("database");

        if (database != config.end())
        {
            const auto account = database->is_object() ? database->find("account") : database->end();

            if (!database->is_object() || database->size() != (account == database->end() ? 0u : 1u) ||
                (account != database->end() && !account->is_string()))
            {
                std::cerr << "config: \"database\" must look like { \"account\": \"postgresql://...\" }\n";
                return std::nullopt;
            }

            if (account != database->end())
            {
                settings.accountDatabaseUrl = account->get<std::string>();
            }
        }

        if (const char *url = std::getenv("ACCOUNT_DATABASE_URL"); url && *url)
        {
            settings.accountDatabaseUrl = url;
        }

        return settings;
    }
} // namespace

int main(int argc, char *argv[])
{
    const std::filesystem::path configPath =
        realtimenet::resolveConfigPath(argc > 1 ? argv[1] : "", "server-config.jsonc");
    const std::optional<EngineSettings> settings = readEngineSettings(configPath);

    if (!settings)
    {
        return 1;
    }

    // 카트리지 코드를 쓰는 서버보다 먼저 만들어 나중에 지워지게 함
    metaverse::CartridgeLibrary library;
    std::string error;

    if (!library.load(settings->cartridgePath, error))
    {
        std::cerr << "Failed to load cartridge " << settings->cartridgePath.string() << ": " << error << '\n';
        return 1;
    }

    std::unique_ptr<metaverse::Cartridge> cartridge = library.createCartridge();

    if (!cartridge)
    {
        std::cerr << "metaverse_create_cartridge() returned no cartridge\n";
        return 1;
    }

    metaverse::EngineServer server(configPath.string(), std::move(cartridge));

    if (!settings->googleClientId.empty())
    {
        server.enableGoogleLogin(settings->googleClientId);
    }

    if (!settings->accountDatabaseUrl.empty())
    {
        if (!server.startAccountDatabase(settings->accountDatabaseUrl))
        {
            return 1;
        }
    }
    else
    {
        std::cerr << "No account database configured, running without login\n";
    }

    return server.run();
}
