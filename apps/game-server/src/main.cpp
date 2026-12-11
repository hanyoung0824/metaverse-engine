// 엔진 서버 실행 파일 metaverse_server의 main()
// 사용법: metaverse_server <config>   (예: deploy/dev/server-config.jsonc. 없으면 실행 파일 옆의 server-config.jsonc)
//
// 엔진 설정 파일의 최상위 항목 (모르는 키가 있으면 오타로 보고 시작하지 않음)
//   "cartridge": 불러올 카트리지. 이름이면 실행 파일 옆의 cartridges/<이름>/, 그 밖에는 설정 파일 기준 경로
//                환경 변수 METAVERSE_CARTRIDGE가 있으면 그 값이 우선
//   "database": { "service": ... } 서비스 DB 접속 문자열. 이 서비스만 쓰는 DB(database/service.sql)
//               환경 변수 SERVICE_DATABASE_URL이 있으면 그 값이 우선
//               운영 서버처럼 비밀번호를 파일에 남기면 안 될 때는 환경 변수를 씀
//   "login": { "service": "marmalade-street", "ticketKeys": ["<공개 키>"] }
//               이 서비스의 이름(로그인 API 서버 설정 services 중 하나)과 입장권 공개 키들(login-api keygen의 둘째 줄)
//               환경 변수 SERVICE_NAME, TICKET_PUBLIC_KEYS(쉼표로 구분)가 있으면 그 값이 우선
//   DB나 login이 없으면 로그인을 받지 않고 실행함
//   "network", "log": realtime-net이 읽음
//
// 카트리지 설정은 카트리지 라이브러리 옆의 cartridge-config.jsonc(없으면 빈 객체)를 읽어 카트리지에 넘김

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
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    struct EngineSettings
    {
        std::filesystem::path cartridgePath;
        nlohmann::json cartridgeConfig = nlohmann::json::object();
        // 비어 있으면 DB 없이 실행 (로그인 불가)
        std::string serviceDatabaseUrl;
        // 비어 있으면 로그인 불가
        std::string service;
        std::vector<std::string> ticketKeys;
    };

    // 쉼표로 나누고 앞뒤 공백을 뺌. 빈 칸은 버림
    std::vector<std::string> splitList(std::string_view text)
    {
        std::vector<std::string> items;

        while (!text.empty())
        {
            const std::size_t comma = text.find(',');
            std::string_view item = text.substr(0, comma);
            text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);

            while (!item.empty() && (item.front() == ' ' || item.front() == '\t'))
            {
                item.remove_prefix(1);
            }

            while (!item.empty() && (item.back() == ' ' || item.back() == '\t'))
            {
                item.remove_suffix(1);
            }

            if (!item.empty())
            {
                items.emplace_back(item);
            }
        }

        return items;
    }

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
            if (key != "cartridge" && key != "database" && key != "login" && key != "network" && key != "log")
            {
                std::cerr << "config: unknown key \"" << key << "\"\n";
                return std::nullopt;
            }
        }

        EngineSettings settings;

        std::string cartridgeName;

        if (const auto cartridge = config.find("cartridge"); cartridge != config.end())
        {
            if (!cartridge->is_string())
            {
                std::cerr << "config: \"cartridge\" must be a cartridge name or a library path\n";
                return std::nullopt;
            }

            cartridgeName = cartridge->get<std::string>();
        }

        if (const char *name = std::getenv("METAVERSE_CARTRIDGE"); name && *name)
        {
            cartridgeName = name;
        }

        if (cartridgeName.empty())
        {
            std::cerr << "config: no cartridge. Set \"cartridge\" or the METAVERSE_CARTRIDGE environment variable\n";
            return std::nullopt;
        }

        settings.cartridgePath = metaverse::resolveCartridgePath(cartridgeName, configPath);

        // 카트리지 설정. 없으면 빈 객체
        if (const std::filesystem::path cartridgeConfigPath =
                settings.cartridgePath.parent_path() / "cartridge-config.jsonc";
            std::filesystem::exists(cartridgeConfigPath))
        {
            try
            {
                settings.cartridgeConfig = realtimenet::loadJsonFile(cartridgeConfigPath);
            }
            catch (const std::exception &e)
            {
                std::cerr << "cartridge config " << cartridgeConfigPath.string() << ": " << e.what() << '\n';
                return std::nullopt;
            }

            if (!settings.cartridgeConfig.is_object())
            {
                std::cerr << "cartridge config " << cartridgeConfigPath.string() << ": must be an object\n";
                return std::nullopt;
            }
        }

        const auto database = config.find("database");

        if (database != config.end())
        {
            const auto service = database->is_object() ? database->find("service") : database->end();

            if (!database->is_object() || database->size() != (service == database->end() ? 0u : 1u) ||
                (service != database->end() && !service->is_string()))
            {
                std::cerr << "config: \"database\" must look like { \"service\": \"postgresql://...\" }\n";
                return std::nullopt;
            }

            if (service != database->end())
            {
                settings.serviceDatabaseUrl = service->get<std::string>();
            }
        }

        if (const char *url = std::getenv("SERVICE_DATABASE_URL"); url && *url)
        {
            settings.serviceDatabaseUrl = url;
        }

        if (const auto login = config.find("login"); login != config.end())
        {
            const char *shape = "config: \"login\" must look like { \"service\": \"name\", \"ticketKeys\": [\"...\"] }\n";

            if (!login->is_object())
            {
                std::cerr << shape;
                return std::nullopt;
            }

            for (const auto &[key, value] : login->items())
            {
                if (key == "service" && value.is_string())
                {
                    settings.service = value.get<std::string>();
                }
                else if (key == "ticketKeys" && value.is_array())
                {
                    for (const auto &item : value)
                    {
                        if (!item.is_string())
                        {
                            std::cerr << shape;
                            return std::nullopt;
                        }

                        settings.ticketKeys.push_back(item.get<std::string>());
                    }
                }
                else
                {
                    std::cerr << shape;
                    return std::nullopt;
                }
            }
        }

        if (const char *name = std::getenv("SERVICE_NAME"); name && *name)
        {
            settings.service = name;
        }

        if (const char *keys = std::getenv("TICKET_PUBLIC_KEYS"); keys && *keys)
        {
            settings.ticketKeys = splitList(keys);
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

    metaverse::EngineServer server(configPath.string(), std::move(cartridge), settings->cartridgeConfig);

    if (!settings->service.empty() || !settings->ticketKeys.empty())
    {
        if (settings->service.empty() || settings->ticketKeys.empty())
        {
            std::cerr << "config: login needs both a service name and ticket public keys\n";
            return 1;
        }

        if (!server.setLogin(settings->service, settings->ticketKeys))
        {
            return 1;
        }
    }

    if (!settings->serviceDatabaseUrl.empty())
    {
        if (!server.startDatabase(settings->serviceDatabaseUrl))
        {
            return 1;
        }
    }
    else
    {
        std::cerr << "No service database configured, running without login\n";
    }

    return server.run();
}
