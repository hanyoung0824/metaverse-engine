#pragma once

#include "metaverse/server/User.hpp"
#include "realtimenet/server/Session.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace metaverse
{
    class EngineServer;

    // 엔진에 끼우는 게임 콘텐츠. 게임 규칙만 담고, 접속, 로그인, 사용자 목록, 계정 DB, 서버 설정은 엔진이 맡음
    // 카트리지는 공유 라이브러리로 빌드함. 엔진의 main()이 엔진 설정의 "cartridge"를 보고 불러와 EngineServer에 넘김
    // (환경 변수 METAVERSE_CARTRIDGE가 우선). 카트리지 설정은 engine.getCartridgeConfig()로 읽음
    // 모든 훅은 네트워크 스레드에서 호출
    class Cartridge
    {
    public:
        virtual ~Cartridge() = default;

        // 로그에 남기는 이름
        virtual std::string_view getName() const = 0;

        // 콘텐츠 패킷 형식이나 의미를 바꾸면 올림. 클라이언트와 다르면 접속 직후 끊김
        virtual std::uint8_t getProtocolVersion() const = 0;

        // 서버를 만든 직후, run() 전에 한 번 불림. 여기서 engine.registerUserHandler()로 패킷을 등록하고
        // 3D 월드를 쓰면 engine.enableWorld()로 켬
        // engine은 카트리지보다 오래 살므로 참조를 저장해 두고 써도 됨
        virtual void onLoad(EngineServer &engine) = 0;

        // 로그인에 성공해 목록에 들어간 직후. 본인에게는 LoginResult를 보낸 뒤
        virtual void onUserEntered(const std::shared_ptr<User> &) {}

        // 연결이 끊겨 재접속을 기다리기 시작함. 아직 목록에 있음
        virtual void onUserDisconnected(const std::shared_ptr<User> &) {}

        // 재접속해 이전 세션을 이어 감
        virtual void onUserReconnected(const std::shared_ptr<User> &) {}

        // 세션이 끝나 목록에서 지운 직후. 이 사용자를 뺀 나머지에게 알리면 됨
        virtual void onUserLeft(const std::shared_ptr<User> &, realtimenet::SessionEndReason) {}

        // 네트워크 스레드가 멈추고 DB에 남은 작업까지 끝난 뒤 불림
        virtual void onServerStopped() {}
    };

    // Cartridge 클래스나 이 헤더가 바뀌어 예전에 빌드한 카트리지와 맞지 않게 되면 올림
    // 엔진은 카트리지를 불러올 때 이 값이 다르면 거부함
    constexpr int cartridgeApiVersion = 3;
} // namespace metaverse

#if defined(_WIN32)
#define METAVERSE_CARTRIDGE_EXPORT extern "C" __declspec(dllexport)
#else
#define METAVERSE_CARTRIDGE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// 카트리지 라이브러리의 진입점. 소스 하나에 METAVERSE_CARTRIDGE(카트리지 클래스)를 한 번 둠
// 엔진은 metaverse_cartridge_api_version()으로 버전을 확인한 뒤 metaverse_create_cartridge()로 카트리지를 만듦
// 만든 카트리지는 엔진이 지우고, 라이브러리는 그 뒤에 내림
#define METAVERSE_CARTRIDGE(Type)                                                                                      \
    METAVERSE_CARTRIDGE_EXPORT int metaverse_cartridge_api_version()                                                   \
    {                                                                                                                  \
        return ::metaverse::cartridgeApiVersion;                                                                       \
    }                                                                                                                  \
    METAVERSE_CARTRIDGE_EXPORT ::metaverse::Cartridge *metaverse_create_cartridge()                                    \
    {                                                                                                                  \
        return new Type();                                                                                             \
    }
