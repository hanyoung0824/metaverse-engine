// 엔진 서버 실행 파일의 main(). metaverse_add_server()가 카트리지와 함께 링크함
// 사용법: <서버> [config]   (기본값: 실행 파일 옆의 server-config.jsonc)
// 설정 파일의 "database": { "url": ... }가 있으면 DB에 접속함. 환경 변수 DATABASE_URL이 있으면 그 값이 우선
// 운영 서버처럼 비밀번호를 파일에 남기면 안 될 때는 환경 변수를 씀

#include "metaverse/server/Cartridge.hpp"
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
    // DB 접속 문자열. 없으면 빈 문자열, 설정 파일의 "database" 영역이 틀리면 nullopt
    // 설정 파일 자체를 못 읽으면 서버가 시작할 때 다시 읽으며 알리므로 여기서는 빈 문자열
    std::optional<std::string> readDatabaseUrl(const std::filesystem::path &configPath)
    {
        if (const char *url = std::getenv("DATABASE_URL"); url && *url)
        {
            return url;
        }

        nlohmann::json config;

        try
        {
            config = realtimenet::loadJsonFile(configPath);
        }
        catch (const std::exception &)
        {
            return std::string();
        }

        const auto database = config.find("database");

        if (database == config.end())
        {
            return std::string();
        }

        const auto url = database->is_object() ? database->find("url") : database->end();

        if (!database->is_object() || (url != database->end() && !url->is_string()))
        {
            std::cerr << "config: \"database\" must be an object with a string \"url\"\n";
            return std::nullopt;
        }

        return url == database->end() ? std::string() : url->get<std::string>();
    }
} // namespace

int main(int argc, char *argv[])
{
    const std::filesystem::path configPath =
        realtimenet::resolveConfigPath(argc > 1 ? argv[1] : "", "server-config.jsonc");
    const std::optional<std::string> databaseUrl = readDatabaseUrl(configPath);

    if (!databaseUrl)
    {
        return 1;
    }

    std::unique_ptr<metaverse::Cartridge> cartridge = metaverse::createCartridge();

    if (!cartridge)
    {
        std::cerr << "createCartridge() returned no cartridge\n";
        return 1;
    }

    metaverse::EngineServer server(configPath.string(), std::move(cartridge));

    if (!databaseUrl->empty())
    {
        if (!server.startDatabase(*databaseUrl))
        {
            return 1;
        }
    }
    else
    {
        std::cerr << "No database configured, running without a database\n";
    }

    return server.run();
}
