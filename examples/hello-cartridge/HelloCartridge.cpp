#include "HelloPackets.hpp"
#include "metaverse/server/Cartridge.hpp"
#include "metaverse/server/EngineServer.hpp"

#include <memory>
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

        std::uint8_t getProtocolVersion() const override
        {
            return hello::protocolVersion;
        }

        void onLoad(metaverse::EngineServer &engine) override
        {
            m_engine = &engine;
            engine.registerUserHandler<hello::c2s::Say>(
                [this](const std::shared_ptr<metaverse::User> &user, const hello::c2s::Say &packet) {
                    m_engine->getUsers().broadcast(hello::s2c::Said(user->getNickname(), packet.text));
                });
        }

        void onUserEntered(const std::shared_ptr<metaverse::User> &user) override
        {
            m_engine->getUsers().broadcast(hello::s2c::Said("", user->getNickname() + " joined"), user.get());
        }

        void onUserLeft(const std::shared_ptr<metaverse::User> &user, realtimenet::SessionEndReason reason) override
        {
            // 서버 종료 때는 모두 나가므로 알리지 않음
            if (reason != realtimenet::SessionEndReason::ServerStopped)
            {
                m_engine->getUsers().broadcast(hello::s2c::Said("", user->getNickname() + " left"));
            }
        }

    private:
        metaverse::EngineServer *m_engine = nullptr;
    };
} // namespace

std::unique_ptr<metaverse::Cartridge> metaverse::createCartridge()
{
    return std::make_unique<HelloCartridge>();
}
