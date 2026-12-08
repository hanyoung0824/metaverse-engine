// 엔진 서버 실행 파일의 main(). metaverse_add_server()가 카트리지와 함께 링크함
// 사용법: <서버> [config]   (기본값: 실행 파일 옆의 server-config.jsonc)
// 환경 변수 DATABASE_URL이 있으면 DB에 접속함. 비밀번호가 들어가므로 설정 파일에 두지 않음

#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/EngineServer.hpp"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

int main(int argc, char *argv[])
{
    std::unique_ptr<metaverse::Cartridge> cartridge = metaverse::createCartridge();

    if (!cartridge)
    {
        std::cerr << "createCartridge() returned no cartridge\n";
        return 1;
    }

    metaverse::EngineServer server(argc > 1 ? argv[1] : "", std::move(cartridge));
    const char *databaseUrl = std::getenv("DATABASE_URL");

    if (databaseUrl && *databaseUrl)
    {
        if (!server.startDatabase(databaseUrl))
        {
            return 1;
        }
    }
    else
    {
        std::cerr << "DATABASE_URL is not set, running without a database\n";
    }

    return server.run();
}
