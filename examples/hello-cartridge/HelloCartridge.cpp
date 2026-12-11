// 가장 작은 카트리지: 위치 동기화(월드)만 켬. 콘텐츠 패킷은 없음
// 새 카트리지를 만들 때 출발점으로 씀. 콘텐츠 패킷은 firstContentPacketId(64)부터 번호를 붙여
// onLoad()에서 등록하고, 패킷 형식을 바꾸면 getProtocolVersion()을 올림

#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/EngineServer.hpp"

#include <cstdint>
#include <string_view>

namespace
{
    class HelloCartridge : public metaverse::Cartridge
    {
    public:
        std::string_view getName() const override
        {
            return "hello";
        }

        // 콘텐츠 프로토콜 버전. 클라이언트 카트리지의 contentProtocolVersion과 같아야 접속됨
        // 엔진 웹 페이지의 빈 카트리지(apps/web-client/src/default-cartridge.ts)가 1을 씀
        std::uint8_t getProtocolVersion() const override
        {
            return 1;
        }

        void onLoad(metaverse::EngineServer &engine) override
        {
            metaverse::WorldSettings world;
            world.boundsMin = {-50.0f, -5.0f, -50.0f};
            world.boundsMax = {50.0f, 20.0f, 50.0f};
            engine.enableWorld(world);
        }
    };
} // namespace

METAVERSE_CARTRIDGE(HelloCartridge)
