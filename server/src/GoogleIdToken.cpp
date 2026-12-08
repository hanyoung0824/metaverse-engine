#include "GoogleIdToken.hpp"

#include "realtimenet/utility/Log.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <nlohmann/json.hpp>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>

#include <array>
#include <cstdint>
#include <exception>
#include <memory>
#include <utility>
#include <vector>

namespace metaverse
{
    namespace
    {
        constexpr const char *keysHost = "www.googleapis.com";
        constexpr const char *keysPath = "/oauth2/v3/certs";

        // 서버와 구글의 시계 차이를 봐줌
        constexpr std::chrono::seconds clockSkew{60};
        // 캐시 기한을 알 수 없을 때, 모르는 kid가 와도 다시 받지 않는 최소 간격
        constexpr std::chrono::hours defaultKeyLifetime{1};

        std::optional<std::vector<std::uint8_t>> decodeBase64Url(std::string_view text)
        {
            std::vector<std::uint8_t> out;
            out.reserve(text.size() * 3 / 4);
            std::uint32_t buffer = 0;
            int bits = 0;

            for (const char c : text)
            {
                int value = 0;

                if (c >= 'A' && c <= 'Z')
                {
                    value = c - 'A';
                }
                else if (c >= 'a' && c <= 'z')
                {
                    value = c - 'a' + 26;
                }
                else if (c >= '0' && c <= '9')
                {
                    value = c - '0' + 52;
                }
                else if (c == '-')
                {
                    value = 62;
                }
                else if (c == '_')
                {
                    value = 63;
                }
                else if (c == '=')
                {
                    break;
                }
                else
                {
                    return std::nullopt;
                }

                buffer = buffer << 6 | static_cast<std::uint32_t>(value);
                bits += 6;

                if (bits >= 8)
                {
                    bits -= 8;
                    out.push_back(static_cast<std::uint8_t>(buffer >> bits & 0xFF));
                }
            }

            return out;
        }

        std::optional<nlohmann::json> decodeJsonPart(std::string_view part)
        {
            const auto bytes = decodeBase64Url(part);

            if (!bytes)
            {
                return std::nullopt;
            }

            nlohmann::json json = nlohmann::json::parse(bytes->begin(), bytes->end(), nullptr, false);
            return json.is_discarded() || !json.is_object() ? std::nullopt : std::optional(std::move(json));
        }

        struct PkeyDeleter
        {
            void operator()(EVP_PKEY *key) const
            {
                EVP_PKEY_free(key);
            }
        };

        using Pkey = std::unique_ptr<EVP_PKEY, PkeyDeleter>;

        // JWK의 n, e(base64url)로 RSA 공개 키를 만듦
        Pkey makeRsaKey(const std::vector<std::uint8_t> &modulus, const std::vector<std::uint8_t> &exponent)
        {
            BIGNUM *n = BN_bin2bn(modulus.data(), static_cast<int>(modulus.size()), nullptr);
            BIGNUM *e = BN_bin2bn(exponent.data(), static_cast<int>(exponent.size()), nullptr);
            OSSL_PARAM_BLD *builder = OSSL_PARAM_BLD_new();
            OSSL_PARAM *params = nullptr;
            EVP_PKEY_CTX *context = EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr);
            EVP_PKEY *key = nullptr;

            if (n && e && builder && context && OSSL_PARAM_BLD_push_BN(builder, OSSL_PKEY_PARAM_RSA_N, n) &&
                OSSL_PARAM_BLD_push_BN(builder, OSSL_PKEY_PARAM_RSA_E, e) &&
                (params = OSSL_PARAM_BLD_to_param(builder)) != nullptr && EVP_PKEY_fromdata_init(context) == 1)
            {
                if (EVP_PKEY_fromdata(context, &key, EVP_PKEY_PUBLIC_KEY, params) != 1)
                {
                    key = nullptr;
                }
            }

            EVP_PKEY_CTX_free(context);
            OSSL_PARAM_free(params);
            OSSL_PARAM_BLD_free(builder);
            BN_free(e);
            BN_free(n);
            return Pkey(key);
        }

        bool verifyRs256(EVP_PKEY *key, std::string_view signedPart, const std::vector<std::uint8_t> &signature)
        {
            EVP_MD_CTX *context = EVP_MD_CTX_new();
            const bool ok =
                context && EVP_DigestVerifyInit(context, nullptr, EVP_sha256(), nullptr, key) == 1 &&
                EVP_DigestVerify(context, signature.data(), signature.size(),
                                 reinterpret_cast<const unsigned char *>(signedPart.data()), signedPart.size()) == 1;
            EVP_MD_CTX_free(context);
            return ok;
        }

        GoogleIdTokenResult invalid(std::string error)
        {
            GoogleIdTokenResult result;
            result.status = GoogleIdTokenStatus::Invalid;
            result.error = std::move(error);
            return result;
        }

        // Cache-Control의 max-age. 없으면 기본값
        std::chrono::seconds readMaxAge(std::string_view cacheControl)
        {
            const std::size_t position = cacheControl.find("max-age=");

            if (position == std::string_view::npos)
            {
                return defaultKeyLifetime;
            }

            long long seconds = 0;

            for (std::size_t i = position + 8;
                 i < cacheControl.size() && cacheControl[i] >= '0' && cacheControl[i] <= '9'; ++i)
            {
                seconds = seconds * 10 + (cacheControl[i] - '0');
            }

            return seconds > 0 ? std::chrono::seconds(seconds) : std::chrono::seconds(defaultKeyLifetime);
        }
    } // namespace

    GoogleIdTokenResult verifyGoogleIdToken(std::string_view token, const nlohmann::json &keys,
                                            std::string_view clientId, std::chrono::system_clock::time_point now)
    {
        const std::size_t firstDot = token.find('.');
        const std::size_t secondDot = firstDot == std::string_view::npos ? firstDot : token.find('.', firstDot + 1);

        if (secondDot == std::string_view::npos || token.find('.', secondDot + 1) != std::string_view::npos)
        {
            return invalid("not a JWT");
        }

        const auto header = decodeJsonPart(token.substr(0, firstDot));
        const auto payload = decodeJsonPart(token.substr(firstDot + 1, secondDot - firstDot - 1));
        const auto signature = decodeBase64Url(token.substr(secondDot + 1));

        if (!header || !payload || !signature)
        {
            return invalid("malformed JWT");
        }

        if (header->value("alg", "") != "RS256")
        {
            return invalid("unsupported algorithm");
        }

        const std::string kid = header->value("kid", "");
        const nlohmann::json *jwk = nullptr;

        if (keys.contains("keys") && keys["keys"].is_array())
        {
            for (const nlohmann::json &candidate : keys["keys"])
            {
                if (candidate.is_object() && candidate.value("kid", "") == kid)
                {
                    jwk = &candidate;
                    break;
                }
            }
        }

        if (kid.empty() || !jwk)
        {
            return invalid("unknown key id");
        }

        const auto modulus = decodeBase64Url(jwk->value("n", ""));
        const auto exponent = decodeBase64Url(jwk->value("e", ""));
        const Pkey key = modulus && exponent ? makeRsaKey(*modulus, *exponent) : Pkey();

        if (!key)
        {
            return invalid("bad public key");
        }

        if (!verifyRs256(key.get(), token.substr(0, secondDot), *signature))
        {
            return invalid("bad signature");
        }

        const std::string issuer = payload->value("iss", "");

        if (issuer != "accounts.google.com" && issuer != "https://accounts.google.com")
        {
            return invalid("wrong issuer");
        }

        if (payload->value("aud", "") != clientId)
        {
            return invalid("wrong audience");
        }

        const auto expires = payload->find("exp");

        if (expires == payload->end() || !expires->is_number_integer() ||
            std::chrono::system_clock::time_point(std::chrono::seconds(expires->get<std::int64_t>())) + clockSkew <=
                now)
        {
            return invalid("expired");
        }

        GoogleIdTokenResult result;
        result.subject = payload->value("sub", "");

        if (result.subject.empty())
        {
            return invalid("no subject");
        }

        result.status = GoogleIdTokenStatus::Valid;
        return result;
    }

    std::optional<GoogleKeys> fetchGoogleKeys(std::string &error)
    {
        namespace asio = boost::asio;
        namespace beast = boost::beast;
        namespace http = beast::http;
        namespace ssl = asio::ssl;

        try
        {
            asio::io_context ioContext;
            ssl::context tls(ssl::context::tls_client);
            tls.set_default_verify_paths();
            tls.set_verify_mode(ssl::verify_peer);

            beast::ssl_stream<beast::tcp_stream> stream(ioContext, tls);

            if (!SSL_set_tlsext_host_name(stream.native_handle(), keysHost))
            {
                error = "cannot set TLS server name";
                return std::nullopt;
            }

            stream.set_verify_callback(ssl::host_name_verification(keysHost));

            asio::ip::tcp::resolver resolver(ioContext);
            beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(10));
            beast::get_lowest_layer(stream).connect(resolver.resolve(keysHost, "443"));
            stream.handshake(ssl::stream_base::client);

            http::request<http::empty_body> request(http::verb::get, keysPath, 11);
            request.set(http::field::host, keysHost);
            request.set(http::field::user_agent, "metaverse-engine");
            http::write(stream, request);

            beast::flat_buffer buffer;
            http::response<http::string_body> response;
            http::read(stream, buffer, response);

            beast::error_code ignored;
            stream.shutdown(ignored);

            if (response.result() != http::status::ok)
            {
                error = "HTTP " + std::to_string(response.result_int());
                return std::nullopt;
            }

            GoogleKeys keys;
            keys.json = std::move(response.body());
            keys.expiresAt = std::chrono::system_clock::now() + readMaxAge(response[http::field::cache_control]);
            return keys;
        }
        catch (const std::exception &e)
        {
            error = e.what();
            return std::nullopt;
        }
    }

    GoogleIdTokenVerifier::GoogleIdTokenVerifier(std::string clientId, PostCallback postCallback, KeyFetcher fetchKeys,
                                                 std::chrono::seconds minFetchInterval)
        : m_clientId(std::move(clientId)), m_postCallback(std::move(postCallback)), m_fetchKeys(std::move(fetchKeys)),
          m_minFetchInterval(minFetchInterval)
    {
        m_thread = std::thread([this] { runThread(); });
    }

    GoogleIdTokenVerifier::~GoogleIdTokenVerifier()
    {
        stop();
    }

    void GoogleIdTokenVerifier::stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
            m_requests.clear();
        }

        m_wake.notify_one();

        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }

    void GoogleIdTokenVerifier::verify(std::string token, Callback callback)
    {
        {
            std::lock_guard lock(m_mutex);

            if (m_stopping)
            {
                return;
            }

            m_requests.push_back({std::move(token), std::move(callback)});
        }

        m_wake.notify_one();
    }

    void GoogleIdTokenVerifier::runThread()
    {
        while (true)
        {
            Request request;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return m_stopping || !m_requests.empty(); });

                if (m_stopping)
                {
                    return;
                }

                request = std::move(m_requests.front());
                m_requests.pop_front();
            }

            GoogleIdTokenResult result = verifyOne(request.token);
            m_postCallback([callback = std::move(request.callback), result = std::move(result)]() mutable {
                callback(std::move(result));
            });
        }
    }

    GoogleIdTokenResult GoogleIdTokenVerifier::verifyOne(const std::string &token)
    {
        const auto now = std::chrono::system_clock::now();

        if ((!m_keys || now >= m_keysExpireAt) && !refreshKeys() && !m_keys)
        {
            GoogleIdTokenResult result;
            result.status = GoogleIdTokenStatus::Unavailable;
            return result;
        }

        GoogleIdTokenResult result = verifyGoogleIdToken(token, *m_keys, m_clientId, now);

        // 구글이 키를 바꿨을 수 있으므로 한 번 다시 받아 봄. 조작된 kid로 계속 받게 하지 않도록 간격을 둠
        if (result.status == GoogleIdTokenStatus::Invalid && result.error == "unknown key id" &&
            std::chrono::steady_clock::now() - m_lastFetch >= m_minFetchInterval && refreshKeys())
        {
            result = verifyGoogleIdToken(token, *m_keys, m_clientId, now);
        }

        return result;
    }

    bool GoogleIdTokenVerifier::refreshKeys()
    {
        // 실패가 이어질 때 요청마다 구글에 붙지 않도록 간격을 둠
        if (m_fetchedOnce && std::chrono::steady_clock::now() - m_lastFetch < m_minFetchInterval)
        {
            return false;
        }

        m_fetchedOnce = true;
        m_lastFetch = std::chrono::steady_clock::now();

        std::string error;
        std::optional<GoogleKeys> fetched = m_fetchKeys(error);

        if (!fetched)
        {
            realtimenet::logError("Failed to fetch Google public keys: ", error);
            return false;
        }

        nlohmann::json keys = nlohmann::json::parse(fetched->json, nullptr, false);

        if (keys.is_discarded() || !keys.is_object())
        {
            realtimenet::logError("Google public keys are not valid JSON");
            return false;
        }

        m_keys = std::make_shared<const nlohmann::json>(std::move(keys));
        m_keysExpireAt = fetched->expiresAt;
        return true;
    }
} // namespace metaverse
