#pragma once

#include "metaverse/protocol/EngineProtocol.hpp"
#include "realtimenet/packet/Packet.hpp"
#include "realtimenet/packet/PacketReader.hpp"
#include "realtimenet/packet/PacketWriter.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace hello
{
    // 콘텐츠 패킷 id는 엔진 패킷과 겹치지 않게 firstContentPacketId부터
    enum class PacketId : std::uint16_t
    {
        C2S_Say = metaverse::firstContentPacketId,
        S2C_Said,
    };

    constexpr std::uint8_t protocolVersion = 1;

    constexpr std::size_t maxTextLength = 256;

    namespace c2s
    {
        class Say : public realtimenet::Packet<PacketId::C2S_Say>
        {
        public:
            Say() = default;
            explicit Say(std::string text) : text(std::move(text)) {}

            bool read(realtimenet::PacketReader &reader) override
            {
                return reader.readString(text);
            }

            bool validate() const override
            {
                return text.size() <= maxTextLength;
            }

            void write(realtimenet::PacketWriter &writer) const override
            {
                writer.writeString(text);
            }

        public:
            std::string text;
        };
    } // namespace c2s

    namespace s2c
    {
        // sender가 비어 있으면 서버 알림
        class Said : public realtimenet::Packet<PacketId::S2C_Said>
        {
        public:
            Said() = default;
            Said(std::string sender, std::string text) : sender(std::move(sender)), text(std::move(text)) {}

            bool read(realtimenet::PacketReader &reader) override
            {
                return reader.readString(sender) && reader.readString(text);
            }

            bool validate() const override
            {
                return sender.size() <= metaverse::maxNicknameBytes && text.size() <= maxTextLength;
            }

            void write(realtimenet::PacketWriter &writer) const override
            {
                writer.writeString(sender);
                writer.writeString(text);
            }

        public:
            std::string sender;
            std::string text;
        };
    } // namespace s2c
} // namespace hello
