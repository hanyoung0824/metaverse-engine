#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace metaverse
{
    enum class GoogleIdTokenStatus
    {
        Valid,
        Invalid,     // 형식, 서명, 발급자, 대상(client ID), 만료 중 하나가 틀림
        Unavailable, // 구글 공개 키를 받지 못함
    };

    struct GoogleIdTokenResult
    {
        GoogleIdTokenStatus status = GoogleIdTokenStatus::Invalid;
        // Valid일 때 구글 계정의 바뀌지 않는 id (sub)
        std::string subject;
        // Invalid일 때 로그에 남길 이유
        std::string error;
    };

    // 구글 ID 토큰(RS256 JWT)을 keys(JWKS, {"keys": [{"kid", "n", "e", ...}]})로 검증함
    // 서명, 발급자(accounts.google.com), 대상(clientId), 만료(1분 여유)를 확인함
    // keys에 토큰의 kid가 없으면 subject 없이 Invalid이고 error는 "unknown key id"
    GoogleIdTokenResult verifyGoogleIdToken(std::string_view token, const nlohmann::json &keys,
                                            std::string_view clientId, std::chrono::system_clock::time_point now);

    // 받아 온 공개 키와 그 키를 믿어도 되는 기한
    struct GoogleKeys
    {
        std::string json;
        std::chrono::system_clock::time_point expiresAt;
    };

    // https://www.googleapis.com/oauth2/v3/certs 를 받음. 실패하면 이유를 error에 담고 nullopt. 부른 스레드를 막음
    std::optional<GoogleKeys> fetchGoogleKeys(std::string &error);

    // 구글 ID 토큰을 검증 스레드 하나에서 차례로 검증함. 공개 키는 기한까지 캐시하고, 모르는 kid가 오면 다시 받음
    // 결과 콜백은 postCallback으로 네트워크 스레드에 넘김
    class GoogleIdTokenVerifier
    {
    public:
        using PostCallback = std::function<void(std::function<void()>)>;
        using KeyFetcher = std::function<std::optional<GoogleKeys>(std::string &error)>;
        using Callback = std::function<void(GoogleIdTokenResult)>;

    public:
        // minFetchInterval: 키를 다시 받는 최소 간격. 조작된 kid로 구글에 계속 붙게 하지 않음
        GoogleIdTokenVerifier(std::string clientId, PostCallback postCallback, KeyFetcher fetchKeys = fetchGoogleKeys,
                              std::chrono::seconds minFetchInterval = std::chrono::seconds(60));

        // stop()을 부름
        ~GoogleIdTokenVerifier();

        GoogleIdTokenVerifier(const GoogleIdTokenVerifier &) = delete;
        GoogleIdTokenVerifier &operator=(const GoogleIdTokenVerifier &) = delete;

        // 남은 검증은 결과를 알리지 않고 버림. 여러 번 불러도 됨
        void stop();

        // 어느 스레드에서든 부를 수 있음. 멈춘 뒤에는 버림
        void verify(std::string token, Callback callback);

    private:
        struct Request
        {
            std::string token;
            Callback callback;
        };

        void runThread();

        GoogleIdTokenResult verifyOne(const std::string &token);

        // 실패하면 false. 캐시는 그대로 둠
        bool refreshKeys();

    private:
        const std::string m_clientId;
        const PostCallback m_postCallback;
        const KeyFetcher m_fetchKeys;
        const std::chrono::seconds m_minFetchInterval;

        // 검증 스레드에서만 씀
        std::shared_ptr<const nlohmann::json> m_keys;
        std::chrono::system_clock::time_point m_keysExpireAt;
        std::chrono::steady_clock::time_point m_lastFetch;
        bool m_fetchedOnce = false;

        std::mutex m_mutex;
        std::condition_variable m_wake;
        std::deque<Request> m_requests;
        bool m_stopping = false;
        std::thread m_thread;
    };
} // namespace metaverse
