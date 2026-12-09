#include "metaverse/protocol/EnginePackets.hpp"
#include "metaverse/protocol/WorldPackets.hpp"

#include <limits>

#include <cstdlib>
#include <iostream>
#include <string>

namespace
{
    int failures = 0;

    void check(bool condition, const char *expression, int line)
    {
        if (!condition)
        {
            std::cerr << "FAILED line " << line << ": " << expression << '\n';
            ++failures;
        }
    }

#define CHECK(expression) check((expression), #expression, __LINE__)

    void nicknameRules()
    {
        using metaverse::isValidNickname;

        CHECK(isValidNickname("holmes"));
        CHECK(isValidNickname("셜록 홈즈"));
        CHECK(isValidNickname("h"));
        // 12글자. 한글은 글자당 3바이트
        CHECK(isValidNickname("가나다라마바사아자차카타"));
        CHECK(isValidNickname("🔍탐정"));

        CHECK(!isValidNickname(""));
        CHECK(!isValidNickname(" holmes"));
        CHECK(!isValidNickname("holmes "));
        CHECK(!isValidNickname("가나다라마바사아자차카타파"));
        CHECK(!isValidNickname("hol\nmes"));
        CHECK(!isValidNickname(std::string("hol\0mes", 7)));
        CHECK(!isValidNickname("hol\x7Fmes"));
        // C1 제어 문자 U+0085
        CHECK(!isValidNickname("hol\xC2\x85mes"));
        // 잘린 UTF-8, 이어지는 바이트로 시작, 너무 긴 인코딩, 서로게이트
        CHECK(!isValidNickname("\xEA\xB0"));
        CHECK(!isValidNickname("\x80holmes"));
        CHECK(!isValidNickname("\xC0\xAF"));
        CHECK(!isValidNickname("\xED\xA0\x80"));
    }

    void protocolVersion()
    {
        CHECK(metaverse::makeProtocolVersion(3) == (metaverse::engineProtocolVersion << 8 | 3));
        CHECK(metaverse::makeProtocolVersion(1) != metaverse::makeProtocolVersion(2));
    }

    template <typename T> T roundTrip(const T &packet)
    {
        auto buffer = packet.serialize();
        T read;

        if (!buffer)
        {
            ++failures;
            return read;
        }

        realtimenet::PacketReader reader(std::span<const std::uint8_t>(*buffer).subspan(4));
        CHECK(read.read(reader) && reader.isEnd() && read.validate());
        return read;
    }

    void loginRoundTrip()
    {
        CHECK(roundTrip(metaverse::c2s::TicketLogin("ticket")).ticket == "ticket");
        CHECK(!roundTrip(metaverse::c2s::TicketLogin("ticket")).replaceExisting);
        CHECK(roundTrip(metaverse::c2s::TicketLogin("ticket", true)).replaceExisting);
        CHECK(!metaverse::c2s::TicketLogin("").validate());
        CHECK(!metaverse::c2s::TicketLogin(std::string(metaverse::maxTicketBytes + 1, 'x')).validate());
        CHECK(!metaverse::c2s::SetNickname(std::string(metaverse::maxNicknameBytes + 1, 'x')).validate());

        const auto result =
            roundTrip(metaverse::s2c::LoginResult(0x1234567890ABCDEFull, metaverse::AuthProvider::Google, "왓슨"));
        CHECK(result.result == metaverse::LoginResult::Ok);
        CHECK(result.userId == 0x1234567890ABCDEFull);
        CHECK(result.provider == metaverse::AuthProvider::Google);
        CHECK(result.nickname == "왓슨");

        metaverse::s2c::LoginResult failed(metaverse::LoginResult::AccountInUse);
        CHECK(failed.validate());
        failed.result = static_cast<metaverse::LoginResult>(99);
        CHECK(!failed.validate());

        CHECK(roundTrip(metaverse::s2c::SetNicknameResult(metaverse::SetNicknameResult::Ok, "홈즈")).nickname ==
              "홈즈");
    }

    void worldRoundTrip()
    {
        using metaverse::Motion;
        using metaverse::Pose;

        const Pose pose{{1.5f, -0.25f, 300.0f}, 3.14159f, Motion::Walk};
        CHECK(roundTrip(metaverse::c2s::Move(pose)).pose == pose);
        CHECK(roundTrip(metaverse::s2c::MoveRejected(pose)).pose == pose);

        const auto entered = roundTrip(metaverse::s2c::WorldEntered(7, pose));
        CHECK(entered.entityId == 7 && entered.pose == pose);

        const auto joined = roundTrip(metaverse::s2c::PlayerJoined(65535, 42, "왓슨", pose));
        CHECK(joined.entityId == 65535 && joined.userId == 42 && joined.nickname == "왓슨" && joined.pose == pose);
        CHECK(roundTrip(metaverse::s2c::PlayerLeft(9)).entityId == 9);

        // 바이트 배치: x 1.5 = 0x3FC00000, little-endian
        const auto buffer = metaverse::c2s::Move(pose).serialize();
        CHECK(buffer && buffer->size() == 4 + metaverse::poseBytes);
        CHECK(buffer && (*buffer)[4] == 0x00 && (*buffer)[6] == 0xC0 && (*buffer)[7] == 0x3F);

        metaverse::s2c::WorldSnapshot snapshot;
        snapshot.serverTime = 123456789;
        snapshot.entries.resize(metaverse::s2c::WorldSnapshot::maxEntries, {3, pose});
        const auto full = roundTrip(snapshot);
        CHECK(full.serverTime == 123456789 && full.entries == snapshot.entries);
        CHECK(snapshot.serialize() && snapshot.serialize()->size() <= realtimenet::maxPacketSize);
        snapshot.entries.push_back({4, pose});
        CHECK(!snapshot.validate());

        // 조작된 값은 validate()에서 걸러짐
        const float bad[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                             metaverse::maxCoordinate * 2};

        for (float value : bad)
        {
            CHECK(!metaverse::c2s::Move(Pose{{value, 0, 0}, 0, Motion::Idle}).validate());
            CHECK(!metaverse::c2s::Move(Pose{{0, 0, value}, 0, Motion::Idle}).validate());
        }

        CHECK(!metaverse::c2s::Move(Pose{{0, 0, 0}, std::numeric_limits<float>::quiet_NaN(), Motion::Idle}).validate());
        CHECK(!metaverse::c2s::Move(Pose{{0, 0, 0}, 0, static_cast<Motion>(3)}).validate());
        CHECK(!metaverse::s2c::PlayerJoined(1, 1, std::string(metaverse::maxNicknameBytes + 1, 'x'), pose).validate());
    }
} // namespace

int main()
{
    nicknameRules();
    protocolVersion();
    loginRoundTrip();
    worldRoundTrip();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
