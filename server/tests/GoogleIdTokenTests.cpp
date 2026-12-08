// 구글 ID 토큰 검증: 서명, 발급자, 대상, 만료, 키 교체

#include "GoogleIdToken.hpp"
#include "TestJwt.hpp"

#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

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

    const std::string clientId = "test-client.apps.googleusercontent.com";

    metaverse::GoogleIdTokenResult verify(const std::string &token, const nlohmann::json &keys)
    {
        return metaverse::verifyGoogleIdToken(token, keys, clientId, std::chrono::system_clock::now());
    }

    void validAndInvalidTokens()
    {
        const testjwt::Signer signer("key-1");
        const testjwt::Signer other("key-1");
        const nlohmann::json keys = {{"keys", {signer.jwk()}}};
        const nlohmann::json payload = testjwt::googlePayload(clientId, "1234567890");

        const auto valid = verify(signer.sign(payload), keys);
        CHECK(valid.status == metaverse::GoogleIdTokenStatus::Valid);
        CHECK(valid.subject == "1234567890");

        // 같은 kid지만 다른 키로 서명
        CHECK(verify(other.sign(payload), keys).error == "bad signature");

        nlohmann::json wrongAudience = payload;
        wrongAudience["aud"] = "someone-else";
        CHECK(verify(signer.sign(wrongAudience), keys).error == "wrong audience");

        nlohmann::json wrongIssuer = payload;
        wrongIssuer["iss"] = "https://evil.example.com";
        CHECK(verify(signer.sign(wrongIssuer), keys).error == "wrong issuer");

        nlohmann::json expired = payload;
        expired["exp"] = payload["iat"].get<std::int64_t>() - 3600;
        CHECK(verify(signer.sign(expired), keys).error == "expired");

        nlohmann::json noSubject = payload;
        noSubject.erase("sub");
        CHECK(verify(signer.sign(noSubject), keys).error == "no subject");

        CHECK(verify(signer.sign(payload, "none"), keys).error == "unsupported algorithm");
        CHECK(verify("not-a-jwt", keys).status == metaverse::GoogleIdTokenStatus::Invalid);
        CHECK(verify("a.b.c.d", keys).status == metaverse::GoogleIdTokenStatus::Invalid);

        // 서명 부분을 바꿔치기
        std::string tampered = signer.sign(payload);
        tampered[tampered.size() - 5] = tampered[tampered.size() - 5] == 'A' ? 'B' : 'A';
        CHECK(verify(tampered, keys).status == metaverse::GoogleIdTokenStatus::Invalid);

        const testjwt::Signer rotated("key-2");
        CHECK(verify(rotated.sign(payload), keys).error == "unknown key id");
    }

    // 검증 스레드: 결과가 콜백으로 오고, 모르는 kid면 키를 다시 받음
    void verifierRefetchesKeys()
    {
        const testjwt::Signer oldKey("old");
        const testjwt::Signer newKey("new");
        int fetches = 0;
        std::mutex mutex;
        std::condition_variable done;
        std::vector<metaverse::GoogleIdTokenResult> results;

        metaverse::GoogleIdTokenVerifier verifier(
            clientId, [](std::function<void()> task) { task(); },
            [&](std::string &) {
                ++fetches;
                const nlohmann::json keys = {{"keys", {fetches == 1 ? oldKey.jwk() : newKey.jwk()}}};
                return std::optional<metaverse::GoogleKeys>(
                    metaverse::GoogleKeys{keys.dump(), std::chrono::system_clock::now() + std::chrono::hours(1)});
            },
            std::chrono::seconds(0));

        auto record = [&](metaverse::GoogleIdTokenResult result) {
            std::lock_guard lock(mutex);
            results.push_back(std::move(result));
            done.notify_one();
        };

        const nlohmann::json payload = testjwt::googlePayload(clientId, "42");
        verifier.verify(oldKey.sign(payload), record);
        verifier.verify(newKey.sign(payload), record);

        std::unique_lock lock(mutex);
        CHECK(done.wait_for(lock, std::chrono::seconds(5), [&] { return results.size() == 2; }));
        CHECK(results.size() == 2 && results[0].status == metaverse::GoogleIdTokenStatus::Valid);
        CHECK(results.size() == 2 && results[1].status == metaverse::GoogleIdTokenStatus::Valid);
        CHECK(fetches == 2);
    }

    void unavailableWhenKeysCannotBeFetched()
    {
        std::promise<metaverse::GoogleIdTokenResult> promise;
        metaverse::GoogleIdTokenVerifier verifier(
            clientId, [](std::function<void()> task) { task(); },
            [](std::string &error) {
                error = "offline";
                return std::optional<metaverse::GoogleKeys>();
            });
        verifier.verify("a.b.c", [&](metaverse::GoogleIdTokenResult result) { promise.set_value(std::move(result)); });
        auto future = promise.get_future();
        CHECK(future.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        CHECK(future.get().status == metaverse::GoogleIdTokenStatus::Unavailable);
    }

    // 실제 구글에서 공개 키를 받음. 네트워크가 필요하므로 METAVERSE_TEST_NETWORK=1일 때만
    void fetchRealKeys()
    {
        const char *network = std::getenv("METAVERSE_TEST_NETWORK");

        if (!network || std::string(network) != "1")
        {
            return;
        }

        std::string error;
        const std::optional<metaverse::GoogleKeys> keys = metaverse::fetchGoogleKeys(error);
        CHECK(keys.has_value());

        if (!keys)
        {
            std::cerr << "fetch failed: " << error << '\n';
            return;
        }

        const nlohmann::json json = nlohmann::json::parse(keys->json, nullptr, false);
        CHECK(json.contains("keys") && json["keys"].is_array() && !json["keys"].empty());
        CHECK(keys->expiresAt > std::chrono::system_clock::now());
        std::cout << "fetched " << json["keys"].size() << " Google keys\n";
    }
} // namespace

int main()
{
    validAndInvalidTokens();
    verifierRefetchesKeys();
    unavailableWhenKeysCannotBeFetched();
    fetchRealKeys();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
