// 입장권 확인(src/Ticket.cpp). DB가 필요 없음
// 골든 값은 로그인 API 서버 테스트(apps/login-api/internal/ticket/ticket_test.go)와 같음. Go가 서명한 입장권을 여기서 확인하고,
// 같은 값을 여기서 서명하면 Go와 똑같은 입장권이 나와야 함(Ed25519 서명은 늘 같음)

#include "Ticket.hpp"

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

    using metaverse::tickets::Check;

    // 시드 바이트 0, 1, ..., 31
    const std::string goldenSigningKey = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8";
    const std::string goldenPublicKey = "A6EHv_POEL4dcN0Y50vAmWfk1jCbpQ1fHdyGZBJVMbg";
    const std::string goldenTicket =
        "AQEAAAAAB1vNFQAAAABw29iAAAECAwQFBgcICQoLDA0ODxBtYXJtYWxhZGUtc3RyZWV09Gq7mnuZDedQ-6ER8-y-D9zcVzA_PbugH8fQnPsvv7Bb6_"
        "43VWKV5CMEpPi6uT5tQ2EvQfVkpctaVa_fQrQTCw";
    constexpr std::int64_t goldenExpiresAt = 1893456000;

    metaverse::tickets::Ticket goldenFields()
    {
        metaverse::tickets::Ticket ticket;
        ticket.provider = metaverse::AuthProvider::Google;
        ticket.userId = 123456789;
        ticket.expiresAt = goldenExpiresAt;
        ticket.service = "marmalade-street";

        for (std::size_t i = 0; i < ticket.nonce.size(); ++i)
        {
            ticket.nonce[i] = static_cast<std::uint8_t>(i);
        }

        return ticket;
    }

    metaverse::tickets::Verifier goldenVerifier()
    {
        metaverse::tickets::Verifier verifier;
        CHECK(verifier.addPublicKey(goldenPublicKey));
        return verifier;
    }

    void base64()
    {
        const std::string text = "metaverse!";
        const std::string encoded =
            metaverse::tickets::encodeBase64Url(reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
        CHECK(encoded == "bWV0YXZlcnNlIQ");
        const auto decoded = metaverse::tickets::decodeBase64Url(encoded);
        CHECK(decoded && std::string(decoded->begin(), decoded->end()) == text);

        // 패딩, 다른 base64 글자, 남는 비트, 불가능한 길이는 받지 않음
        CHECK(!metaverse::tickets::decodeBase64Url("bWV0YXZlcnNlIQ=="));
        CHECK(!metaverse::tickets::decodeBase64Url("ab+/"));
        CHECK(!metaverse::tickets::decodeBase64Url("bWV0YXZlcnNlIR"));
        CHECK(!metaverse::tickets::decodeBase64Url("abcde"));
    }

    void golden()
    {
        const auto verifier = goldenVerifier();
        metaverse::tickets::Ticket ticket;
        CHECK(verifier.verify(goldenTicket, "marmalade-street", goldenExpiresAt - 60, ticket) == Check::Ok);
        CHECK(ticket.provider == metaverse::AuthProvider::Google);
        CHECK(ticket.userId == 123456789u);
        CHECK(ticket.expiresAt == goldenExpiresAt);
        CHECK(ticket.service == "marmalade-street");
        CHECK(ticket.nonceHex() == "000102030405060708090a0b0c0d0e0f");

        // 같은 키와 값으로 서명하면 Go와 같은 입장권과 공개 키
        CHECK(metaverse::tickets::sign(goldenSigningKey, goldenFields()) == goldenTicket);
        CHECK(metaverse::tickets::publicKeyOf(goldenSigningKey) == goldenPublicKey);
        CHECK(!metaverse::tickets::publicKeyOf("short"));
    }

    void rejects()
    {
        const auto verifier = goldenVerifier();
        const std::int64_t now = goldenExpiresAt - 60;
        metaverse::tickets::Ticket ticket;

        // 다른 서비스, 기한 (시계 차이 30초까지는 받음), 너무 먼 미래
        CHECK(verifier.verify(goldenTicket, "other-game", now, ticket) == Check::WrongService);
        CHECK(verifier.verify(goldenTicket, "marmalade-street", goldenExpiresAt + 30, ticket) == Check::Ok);
        CHECK(verifier.verify(goldenTicket, "marmalade-street", goldenExpiresAt + 31, ticket) == Check::Expired);
        CHECK(verifier.verify(goldenTicket, "marmalade-street", goldenExpiresAt - 631, ticket) == Check::Expired);

        // 한 글자만 바꿔도 서명이 틀림
        std::string tampered = goldenTicket;
        tampered[8] = tampered[8] == 'A' ? 'B' : 'A';
        CHECK(verifier.verify(tampered, "marmalade-street", now, ticket) == Check::BadSignature);

        for (const std::string bad : {std::string(), std::string("unknown"), goldenTicket.substr(0, 60),
                                      goldenTicket + "AA", "!" + goldenTicket.substr(1)})
        {
            CHECK(verifier.verify(bad, "marmalade-street", now, ticket) == Check::Malformed);
        }

        // 다른 키로 서명한 입장권, 키가 없는 확인기
        metaverse::tickets::Ticket fields = goldenFields();
        const auto otherKey = metaverse::tickets::sign("BwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwc", fields);
        CHECK(otherKey.has_value());
        CHECK(verifier.verify(*otherKey, "marmalade-street", now, ticket) == Check::BadSignature);
        CHECK(metaverse::tickets::Verifier().verify(goldenTicket, "marmalade-street", now, ticket) ==
              Check::BadSignature);

        // 틀린 키, 틀린 서비스 이름으로는 만들지 않음
        metaverse::tickets::Verifier keys;
        CHECK(!keys.addPublicKey("short"));
        CHECK(!keys.addPublicKey(goldenSigningKey + "AA"));
        CHECK(!keys.hasKeys());
        fields.service = "Bad_Name";
        CHECK(!metaverse::tickets::sign(goldenSigningKey, fields));
    }

    // 키를 바꾸는 동안에는 새 키와 옛 키를 함께 받음
    void keyRotation()
    {
        metaverse::tickets::Verifier verifier;
        CHECK(verifier.addPublicKey("ZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmZmY"));
        CHECK(verifier.addPublicKey(goldenPublicKey));
        metaverse::tickets::Ticket ticket;
        CHECK(verifier.verify(goldenTicket, "marmalade-street", goldenExpiresAt, ticket) == Check::Ok);
    }

    void serviceNames()
    {
        for (const char *name : {"a", "marmalade-street", "game2"})
        {
            CHECK(metaverse::tickets::isValidService(name));
        }

        for (const char *name : {"", "-game", "Game", "my_game", "게임"})
        {
            CHECK(!metaverse::tickets::isValidService(name));
        }

        CHECK(metaverse::tickets::isValidService(std::string(64, 'a')));
        CHECK(!metaverse::tickets::isValidService(std::string(65, 'a')));
    }
} // namespace

int main()
{
    base64();
    golden();
    rejects();
    keyRotation();
    serviceNames();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? 0 : 1;
}
