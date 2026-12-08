#include "metaverse/protocol/EnginePackets.hpp"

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
        roundTrip(metaverse::c2s::GuestLogin());
        CHECK(roundTrip(metaverse::c2s::TokenLogin("token")).loginToken == "token");
        CHECK(!metaverse::c2s::TokenLogin("").validate());
        CHECK(!metaverse::c2s::TokenLogin(std::string(metaverse::maxLoginTokenBytes + 1, 'x')).validate());

        const auto social = roundTrip(metaverse::c2s::SocialLogin(metaverse::AuthProvider::Google, "a.b.c"));
        CHECK(social.provider == metaverse::AuthProvider::Google && social.credential == "a.b.c");
        CHECK(!metaverse::c2s::SocialLogin(metaverse::AuthProvider::Google, "").validate());
        // 게스트나 모르는 방식은 소셜 로그인이 아님
        CHECK(!metaverse::c2s::SocialLogin(metaverse::AuthProvider::Guest, "a.b.c").validate());
        CHECK(!metaverse::c2s::LinkAccount(static_cast<metaverse::AuthProvider>(99), "a.b.c").validate());
        CHECK(roundTrip(metaverse::c2s::LinkAccount(metaverse::AuthProvider::Google, "x.y.z")).credential == "x.y.z");
        CHECK(!metaverse::c2s::SetNickname(std::string(metaverse::maxNicknameBytes + 1, 'x')).validate());

        const auto result = roundTrip(
            metaverse::s2c::LoginResult(0x1234567890ABCDEFull, metaverse::AuthProvider::Google, "왓슨", "secret"));
        CHECK(result.result == metaverse::LoginResult::Ok);
        CHECK(result.userId == 0x1234567890ABCDEFull);
        CHECK(result.provider == metaverse::AuthProvider::Google);
        CHECK(result.nickname == "왓슨" && result.loginToken == "secret");

        metaverse::s2c::LoginResult failed(metaverse::LoginResult::AccountInUse);
        CHECK(failed.validate());
        failed.result = static_cast<metaverse::LoginResult>(99);
        CHECK(!failed.validate());

        CHECK(roundTrip(metaverse::s2c::SetNicknameResult(metaverse::SetNicknameResult::Ok, "홈즈")).nickname ==
              "홈즈");
        CHECK(roundTrip(metaverse::s2c::LinkAccountResult(metaverse::LinkAccountResult::NotGuest)).result ==
              metaverse::LinkAccountResult::NotGuest);
    }
} // namespace

int main()
{
    nicknameRules();
    protocolVersion();
    loginRoundTrip();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
