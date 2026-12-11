// 엔진 패킷 골든 바이트 (vectors/engine-packets.json). TS 쪽은 packages/client-sdk/tests/golden.test.ts
// 패킷마다 fields로 패킷을 만들어 bytes와 같은지, bytes를 읽어 다시 쓰면 같은 바이트가 나오는지 확인함
// bytes가 없는 항목은 만든 바이트를 출력하고 실패함 (새 패킷을 넣을 때 값을 얻는 용도)

#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/protocol/WorldPackets.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace
{
    using nlohmann::json;

    int failures = 0;

    void fail(const std::string &name, const std::string &message)
    {
        std::cerr << "FAILED " << name << ": " << message << '\n';
        ++failures;
    }

    std::string toHex(std::span<const std::uint8_t> bytes)
    {
        static constexpr char digits[] = "0123456789abcdef";
        std::string text;

        for (std::uint8_t byte : bytes)
        {
            text += digits[byte >> 4];
            text += digits[byte & 0x0F];
        }

        return text;
    }

    std::vector<std::uint8_t> fromHex(const std::string &text)
    {
        std::vector<std::uint8_t> bytes;

        for (std::size_t i = 0; i + 1 < text.size(); i += 2)
            bytes.push_back(static_cast<std::uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));

        return bytes;
    }

    std::uint64_t toUInt64(const json &value)
    {
        return std::stoull(value.get<std::string>());
    }

    metaverse::Pose toPose(const json &value)
    {
        metaverse::Pose pose;
        pose.position = {value["position"]["x"].get<float>(), value["position"]["y"].get<float>(),
                         value["position"]["z"].get<float>()};
        pose.yaw = value["yaw"].get<float>();
        pose.motion = static_cast<metaverse::Motion>(value["motion"].get<int>());
        return pose;
    }

    template <typename T> void check(const json &vector, const T &packet)
    {
        const std::string name = vector["name"].get<std::string>();
        const auto buffer = packet.serialize();

        if (!buffer)
        {
            fail(name, "serialize failed");
            return;
        }

        const std::string written = toHex(*buffer);

        if (!vector.contains("bytes"))
        {
            fail(name, "no bytes; written " + written);
            return;
        }

        const std::string expected = vector["bytes"].get<std::string>();

        if (written != expected)
            fail(name, "written " + written + ", expected " + expected);

        if (!packet.validate())
            fail(name, "validate failed");

        const std::vector<std::uint8_t> bytes = fromHex(expected);
        T read;
        realtimenet::PacketReader reader(std::span<const std::uint8_t>(bytes).subspan(4));

        if (!read.read(reader) || !reader.isEnd() || !read.validate())
        {
            fail(name, "read failed");
            return;
        }

        if (const auto again = read.serialize(); !again || toHex(*again) != expected)
            fail(name, "read and written again differs");
    }

    void checkVector(const json &vector)
    {
        const std::string name = vector["name"].get<std::string>();
        const json &fields = vector["fields"];

        if (name == "TicketLogin")
        {
            check(vector, metaverse::c2s::TicketLogin(fields["ticket"].get<std::string>(),
                                                      fields["replaceExisting"].get<bool>()));
        }
        else if (name == "LoginResult")
        {
            metaverse::s2c::LoginResult packet;
            packet.result = static_cast<metaverse::LoginResult>(fields["result"].get<int>());
            packet.userId = toUInt64(fields["userId"]);
            packet.provider = static_cast<metaverse::AuthProvider>(fields["provider"].get<int>());
            packet.nickname = fields["nickname"].get<std::string>();
            check(vector, packet);
        }
        else if (name == "SetNickname")
        {
            check(vector, metaverse::c2s::SetNickname(fields["nickname"].get<std::string>()));
        }
        else if (name == "SetNicknameResult")
        {
            metaverse::s2c::SetNicknameResult packet;
            packet.result = static_cast<metaverse::SetNicknameResult>(fields["result"].get<int>());
            packet.nickname = fields["nickname"].get<std::string>();
            check(vector, packet);
        }
        else if (name == "Move")
        {
            check(vector, metaverse::c2s::Move(toPose(fields["pose"])));
        }
        else if (name == "MoveRejected")
        {
            check(vector, metaverse::s2c::MoveRejected(toPose(fields["pose"])));
        }
        else if (name == "WorldEntered")
        {
            check(vector, metaverse::s2c::WorldEntered(fields["entityId"].get<metaverse::EntityId>(),
                                                       toPose(fields["pose"])));
        }
        else if (name == "WorldSnapshot")
        {
            metaverse::s2c::WorldSnapshot packet;
            packet.serverTime = toUInt64(fields["serverTime"]);

            for (const json &entry : fields["entries"])
                packet.entries.push_back({entry["entityId"].get<metaverse::EntityId>(), toPose(entry["pose"])});

            check(vector, packet);
        }
        else if (name == "PlayerJoined")
        {
            check(vector, metaverse::s2c::PlayerJoined(fields["entityId"].get<metaverse::EntityId>(),
                                                       toUInt64(fields["userId"]),
                                                       fields["nickname"].get<std::string>(), toPose(fields["pose"])));
        }
        else if (name == "PlayerLeft")
        {
            check(vector, metaverse::s2c::PlayerLeft(fields["entityId"].get<metaverse::EntityId>()));
        }
        else
        {
            fail(name, "unknown packet");
        }
    }
} // namespace

int main()
{
    std::ifstream file(METAVERSE_PROTOCOL_VECTORS);

    if (!file)
    {
        std::cerr << "cannot open " << METAVERSE_PROTOCOL_VECTORS << '\n';
        return EXIT_FAILURE;
    }

    const json vectors = json::parse(file);

    if (vectors["engineProtocolVersion"].get<int>() != metaverse::engineProtocolVersion)
        fail("engineProtocolVersion", "vectors are for another version");

    for (const json &vector : vectors["packets"])
        checkVector(vector);

    if (failures != 0)
    {
        std::cerr << failures << " failure(s)\n";
        return EXIT_FAILURE;
    }

    std::cout << "all tests passed\n";
    return EXIT_SUCCESS;
}
