#include "LoginServer.hpp"

#include "Accounts.hpp"
#include "GoogleIdToken.hpp"
#include "metaverse/server/Database.hpp"
#include "realtimenet/utility/Log.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <iostream>
#include <optional>
#include <string_view>
#include <utility>

namespace metaverse
{
    namespace
    {
        namespace asio = boost::asio;
        namespace beast = boost::beast;
        namespace http = beast::http;
        using tcp = asio::ip::tcp;

        using Request = http::request<http::string_body>;
        using Response = http::response<http::string_body>;
        using Respond = std::function<void(Response)>;

        constexpr std::string_view cookieName = "metaverse_login";
        constexpr std::size_t maxBodyBytes = 16 * 1024;
        constexpr std::size_t maxCredentialBytes = 3072;

        nlohmann::json accountJson(const accounts::Account &account)
        {
            return {{"userId", std::to_string(account.userId)},
                    {"provider", static_cast<int>(account.provider)},
                    {"nickname", account.nickname}};
        }

        // Cookie 헤더에서 로그인 토큰을 찾음. 없으면 빈 문자열
        std::string readLoginCookie(const Request &request)
        {
            const auto [first, last] = request.equal_range(http::field::cookie);

            for (auto field = first; field != last; ++field)
            {
                std::string_view rest(field->value().data(), field->value().size());

                while (!rest.empty())
                {
                    const std::size_t end = rest.find(';');
                    std::string_view pair = rest.substr(0, end);
                    rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);

                    while (!pair.empty() && pair.front() == ' ')
                    {
                        pair.remove_prefix(1);
                    }

                    if (pair.size() > cookieName.size() && pair.starts_with(cookieName) &&
                        pair[cookieName.size()] == '=')
                    {
                        return std::string(pair.substr(cookieName.size() + 1));
                    }
                }
            }

            return {};
        }

        // 1:1 HTTP 연결. 요청을 하나씩 읽어 처리하고 응답을 보낸 뒤 다음 요청을 읽음
        class HttpSession : public std::enable_shared_from_this<HttpSession>
        {
        public:
            using Handler = std::function<void(Request, Respond)>;

            HttpSession(tcp::socket socket, Handler &handler) : m_stream(std::move(socket)), m_handler(handler) {}

            void read()
            {
                m_parser.emplace();
                m_parser->body_limit(maxBodyBytes);
                m_stream.expires_after(std::chrono::seconds(30));
                http::async_read(m_stream, m_buffer, *m_parser,
                                 [self = shared_from_this()](beast::error_code error, std::size_t) {
                                     if (error)
                                     {
                                         self->close();
                                         return;
                                     }

                                     self->m_handler(self->m_parser->release(),
                                                     [self](Response response) { self->write(std::move(response)); });
                                 });
            }

        private:
            void write(Response response)
            {
                auto shared = std::make_shared<Response>(std::move(response));
                m_stream.expires_after(std::chrono::seconds(30));
                http::async_write(m_stream, *shared,
                                  [self = shared_from_this(), shared](beast::error_code error, std::size_t) {
                                      if (error || !shared->keep_alive())
                                      {
                                          self->close();
                                          return;
                                      }

                                      self->read();
                                  });
            }

            void close()
            {
                beast::error_code ignored;
                m_stream.socket().shutdown(tcp::socket::shutdown_both, ignored);
            }

        private:
            beast::tcp_stream m_stream;
            beast::flat_buffer m_buffer;
            std::optional<http::request_parser<http::string_body>> m_parser;
            Handler &m_handler;
        };
    } // namespace

    struct LoginServer::Impl
    {
        explicit Impl(LoginSettings settings) : settings(std::move(settings)) {}

        // 콜백이 쓰는 것보다 먼저 만들고 나중에 없앰
        asio::io_context io;
        LoginSettings settings;
        tcp::acceptor acceptor{io};
        Database database{[this](std::function<void()> task) { asio::post(io, std::move(task)); }};
        std::unique_ptr<GoogleIdTokenVerifier> google;
        std::string testGoogleKeys;
        HttpSession::Handler handler = [this](Request request, Respond respond) {
            handle(std::move(request), std::move(respond));
        };

        ~Impl()
        {
            if (google)
            {
                google->stop();
            }

            database.stop();
        }

        void accept()
        {
            acceptor.async_accept([this](beast::error_code error, tcp::socket socket) {
                if (error)
                {
                    // 멈출 때 acceptor를 닫으면 여기로 옴
                    if (acceptor.is_open())
                    {
                        accept();
                    }

                    return;
                }

                std::make_shared<HttpSession>(std::move(socket), handler)->read();
                accept();
            });
        }

        std::string cookie(std::string_view token, std::chrono::seconds maxAge) const
        {
            std::string value = std::string(cookieName) + '=' + std::string(token) +
                                "; Path=/auth; Max-Age=" + std::to_string(maxAge.count()) +
                                "; HttpOnly; SameSite=Strict";

            if (settings.secureCookie)
            {
                value += "; Secure";
            }

            return value;
        }

        static Response json(const Request &request, http::status status, const nlohmann::json &body,
                             const std::string &setCookie = "")
        {
            Response response(status, request.version());
            response.set(http::field::content_type, "application/json");
            response.set(http::field::cache_control, "no-store");

            if (!setCookie.empty())
            {
                response.set(http::field::set_cookie, setCookie);
            }

            response.keep_alive(request.keep_alive());
            response.body() = body.dump();
            response.prepare_payload();
            return response;
        }

        static Response error(const Request &request, http::status status, std::string_view name,
                              const std::string &setCookie = "")
        {
            return json(request, status, {{"error", name}}, setCookie);
        }

        Response clearCookieError(const Request &request)
        {
            return error(request, http::status::unauthorized, "NotLoggedIn", cookie("", std::chrono::seconds(0)));
        }

        void handle(Request request, Respond respond)
        {
            std::string_view target(request.target().data(), request.target().size());
            target = target.substr(0, target.find('?'));
            const bool isPost = request.method() == http::verb::post;

            if (target == "/auth/me" && request.method() == http::verb::get)
            {
                handleMe(std::move(request), std::move(respond));
                return;
            }

            if (target != "/auth/guest" && target != "/auth/social" && target != "/auth/link" &&
                target != "/auth/ticket" && target != "/auth/logout")
            {
                respond(error(request, http::status::not_found, "NotFound"));
                return;
            }

            if (!isPost)
            {
                respond(error(request, http::status::method_not_allowed, "MethodNotAllowed"));
                return;
            }

            // 다른 사이트의 폼은 JSON을 보낼 수 없음(보내려면 브라우저가 먼저 허락을 구함). SameSite 쿠키와 함께 CSRF를
            // 막음
            const std::string_view contentType(request[http::field::content_type].data(),
                                               request[http::field::content_type].size());

            if (!contentType.starts_with("application/json"))
            {
                respond(error(request, http::status::unsupported_media_type, "JsonRequired"));
                return;
            }

            if (!database.isRunning())
            {
                respond(error(request, http::status::service_unavailable, "Unavailable"));
                return;
            }

            if (target == "/auth/guest")
            {
                handleGuest(std::move(request), std::move(respond));
            }
            else if (target == "/auth/social")
            {
                handleSocial(std::move(request), std::move(respond), false);
            }
            else if (target == "/auth/link")
            {
                handleSocial(std::move(request), std::move(respond), true);
            }
            else if (target == "/auth/ticket")
            {
                handleTicket(std::move(request), std::move(respond));
            }
            else
            {
                handleLogout(std::move(request), std::move(respond));
            }
        }

        void handleMe(Request request, Respond respond)
        {
            std::string token = readLoginCookie(request);

            if (token.empty())
            {
                respond(error(request, http::status::unauthorized, "NotLoggedIn"));
                return;
            }

            if (!database.isRunning())
            {
                respond(error(request, http::status::service_unavailable, "Unavailable"));
                return;
            }

            database.execute([token](pqxx::work &work) { return accounts::findByToken(work, token); },
                             [this, request = std::move(request),
                              respond = std::move(respond)](std::optional<std::optional<accounts::Account>> found) {
                                 if (!found)
                                 {
                                     respond(error(request, http::status::service_unavailable, "Unavailable"));
                                 }
                                 else if (!*found)
                                 {
                                     respond(clearCookieError(request));
                                 }
                                 else
                                 {
                                     respond(json(request, http::status::ok, {{"account", accountJson(**found)}}));
                                 }
                             });
        }

        void handleGuest(Request request, Respond respond)
        {
            // 이 브라우저가 쓰던 로그인 토큰은 버림
            std::string oldToken = readLoginCookie(request);

            database.execute(
                [oldToken](pqxx::work &work) {
                    if (!oldToken.empty())
                    {
                        accounts::revokeToken(work, oldToken);
                    }

                    return accounts::createGuest(work);
                },
                [this, request = std::move(request),
                 respond = std::move(respond)](std::optional<std::pair<accounts::Account, std::string>> created) {
                    if (!created)
                    {
                        respond(error(request, http::status::service_unavailable, "Unavailable"));
                        return;
                    }

                    realtimenet::logInfo("New guest account ", created->first.userId);
                    respond(json(request, http::status::ok, {{"account", accountJson(created->first)}},
                                 cookie(created->second, settings.cookieLifetime)));
                });
        }

        // 소셜 로그인(link가 false)과 게스트 계정 연동(link가 true). 자격 증명 검증까지는 같음
        void handleSocial(Request request, Respond respond, bool link)
        {
            AuthProvider provider = AuthProvider::Guest;
            std::string credential;

            try
            {
                const nlohmann::json body = nlohmann::json::parse(request.body());
                provider = static_cast<AuthProvider>(body.at("provider").get<std::uint16_t>());
                credential = body.at("credential").get<std::string>();
            }
            catch (const nlohmann::json::exception &)
            {
                respond(error(request, http::status::bad_request, "BadRequest"));
                return;
            }

            if (!isSocialProvider(provider) || credential.empty() || credential.size() > maxCredentialBytes)
            {
                respond(error(request, http::status::bad_request, "BadRequest"));
                return;
            }

            std::string token = readLoginCookie(request);

            if (link && token.empty())
            {
                respond(error(request, http::status::unauthorized, "NotLoggedIn"));
                return;
            }

            // 소셜 로그인 방식을 늘리면 여기서 그 검증기로 나눔
            if (provider != AuthProvider::Google || !google)
            {
                respond(error(request, http::status::service_unavailable, "Unavailable"));
                return;
            }

            auto shared = std::make_shared<Request>(std::move(request));
            google->verify(std::move(credential), [this, shared, respond = std::move(respond), provider, link,
                                                   token = std::move(token)](GoogleIdTokenResult result) {
                if (result.status == GoogleIdTokenStatus::Unavailable)
                {
                    respond(error(*shared, http::status::service_unavailable, "Unavailable"));
                }
                else if (result.status == GoogleIdTokenStatus::Invalid)
                {
                    realtimenet::logInfo("Invalid Google token: ", result.error);
                    respond(error(*shared, http::status::unauthorized, "InvalidCredential"));
                }
                else if (link)
                {
                    linkAccount(*shared, respond, token, provider, std::move(result.subject));
                }
                else
                {
                    socialLogin(*shared, respond, token, provider, std::move(result.subject));
                }
            });
        }

        void socialLogin(const Request &request, const Respond &respond, const std::string &oldToken,
                         AuthProvider provider, std::string subject)
        {
            // 처음 보는 소셜 계정이면 새 계정을 만듦. 이 브라우저가 쓰던 로그인 토큰은 버리고 새로 줌
            database.execute(
                [oldToken, provider, subject = std::move(subject)](pqxx::work &work) {
                    if (!oldToken.empty())
                    {
                        accounts::revokeToken(work, oldToken);
                    }

                    std::optional<accounts::Account> found = accounts::login(work, provider, subject);
                    accounts::Account account = found ? *found : accounts::create(work, provider, subject);
                    std::string token = accounts::issueToken(work, account.userId);
                    return std::pair{std::move(account), std::move(token)};
                },
                [this, request, respond](std::optional<std::pair<accounts::Account, std::string>> login) {
                    if (!login)
                    {
                        respond(error(request, http::status::service_unavailable, "Unavailable"));
                        return;
                    }

                    respond(json(request, http::status::ok, {{"account", accountJson(login->first)}},
                                 cookie(login->second, settings.cookieLifetime)));
                });
        }

        enum class LinkOutcome
        {
            Linked,
            NotLoggedIn,
            NotGuest,
            InUse,
        };

        void linkAccount(const Request &request, const Respond &respond, const std::string &token,
                         AuthProvider provider, std::string subject)
        {
            // 게스트 계정이 소셜 계정으로 바뀜. 쿠키의 로그인 토큰은 그대로 씀
            database.execute(
                [token, provider, subject = std::move(subject)](pqxx::work &work) {
                    std::optional<accounts::Account> account = accounts::findByToken(work, token);

                    if (!account)
                    {
                        return std::pair{LinkOutcome::NotLoggedIn, accounts::Account{}};
                    }

                    switch (accounts::convertGuest(work, account->userId, provider, subject))
                    {
                        case accounts::ConvertOutcome::Converted:
                            account->provider = provider;
                            return std::pair{LinkOutcome::Linked, *account};
                        case accounts::ConvertOutcome::NotGuest:
                            return std::pair{LinkOutcome::NotGuest, *account};
                        case accounts::ConvertOutcome::InUse:
                            break;
                    }

                    return std::pair{LinkOutcome::InUse, *account};
                },
                [this, request, respond](std::optional<std::pair<LinkOutcome, accounts::Account>> outcome) {
                    if (!outcome)
                    {
                        respond(error(request, http::status::service_unavailable, "Unavailable"));
                        return;
                    }

                    switch (outcome->first)
                    {
                        case LinkOutcome::Linked:
                            realtimenet::logInfo("User ", outcome->second.userId, " linked a social account");
                            respond(json(request, http::status::ok, {{"account", accountJson(outcome->second)}}));
                            return;
                        case LinkOutcome::NotLoggedIn:
                            respond(clearCookieError(request));
                            return;
                        case LinkOutcome::NotGuest:
                            respond(error(request, http::status::conflict, "NotGuest"));
                            return;
                        case LinkOutcome::InUse:
                            respond(error(request, http::status::conflict, "AccountInUse"));
                            return;
                    }
                });
        }

        void handleTicket(Request request, Respond respond)
        {
            std::string token = readLoginCookie(request);

            if (token.empty())
            {
                respond(error(request, http::status::unauthorized, "NotLoggedIn"));
                return;
            }

            database.execute(
                [token, lifetime = settings.ticketLifetime](pqxx::work &work) {
                    std::optional<accounts::Account> account = accounts::findByToken(work, token);
                    std::string ticket = account ? accounts::issueTicket(work, account->userId, lifetime) : "";
                    return std::pair{std::move(account), std::move(ticket)};
                },
                [this, request = std::move(request), respond = std::move(respond)](
                    std::optional<std::pair<std::optional<accounts::Account>, std::string>> issued) {
                    if (!issued)
                    {
                        respond(error(request, http::status::service_unavailable, "Unavailable"));
                    }
                    else if (!issued->first)
                    {
                        respond(clearCookieError(request));
                    }
                    else
                    {
                        respond(json(request, http::status::ok,
                                     {{"ticket", issued->second}, {"account", accountJson(*issued->first)}}));
                    }
                });
        }

        void handleLogout(Request request, Respond respond)
        {
            std::string token = readLoginCookie(request);
            const std::string cleared = cookie("", std::chrono::seconds(0));

            if (token.empty())
            {
                respond(json(request, http::status::ok, nlohmann::json::object(), cleared));
                return;
            }

            database.execute([token](pqxx::work &work) { accounts::revokeToken(work, token); },
                             [request = std::move(request), respond = std::move(respond), cleared](bool) {
                                 respond(json(request, http::status::ok, nlohmann::json::object(), cleared));
                             });
        }
    };

    LoginServer::LoginServer(LoginSettings settings) : m_impl(std::make_unique<Impl>(std::move(settings))) {}

    LoginServer::~LoginServer() = default;

    void LoginServer::useGoogleKeys(std::string keysJson)
    {
        m_impl->testGoogleKeys = std::move(keysJson);
    }

    bool LoginServer::start()
    {
        Impl &impl = *m_impl;

        if (impl.settings.accountDatabaseUrl.empty())
        {
            std::cerr << "login: no account database configured\n";
            return false;
        }

        if (!impl.database.start(impl.settings.accountDatabaseUrl))
        {
            return false;
        }

        if (!impl.settings.googleClientId.empty())
        {
            auto post = [&impl](std::function<void()> task) { asio::post(impl.io, std::move(task)); };

            if (impl.testGoogleKeys.empty())
            {
                impl.google = std::make_unique<GoogleIdTokenVerifier>(impl.settings.googleClientId, post);
            }
            else
            {
                impl.google = std::make_unique<GoogleIdTokenVerifier>(
                    impl.settings.googleClientId, post, [keys = impl.testGoogleKeys](std::string &) {
                        return std::optional<GoogleKeys>(
                            GoogleKeys{keys, std::chrono::system_clock::now() + std::chrono::hours(24)});
                    });
            }
        }

        beast::error_code error;
        const tcp::endpoint endpoint(asio::ip::make_address(impl.settings.address, error), impl.settings.port);

        if (!error)
        {
            impl.acceptor.open(endpoint.protocol(), error);
        }

        if (!error)
        {
            impl.acceptor.set_option(asio::socket_base::reuse_address(true), error);
        }

        if (!error)
        {
            impl.acceptor.bind(endpoint, error);
        }

        if (!error)
        {
            impl.acceptor.listen(asio::socket_base::max_listen_connections, error);
        }

        if (error)
        {
            std::cerr << "login: cannot listen on " << impl.settings.address << ':' << impl.settings.port << ": "
                      << error.message() << '\n';
            return false;
        }

        impl.accept();
        return true;
    }

    void LoginServer::run()
    {
        realtimenet::logInfo("Login server listening on ", m_impl->settings.address, ':', getPort(),
                             m_impl->google ? " (Google login on)" : " (Google login off)");
        m_impl->io.run();
    }

    void LoginServer::stop()
    {
        asio::post(m_impl->io, [impl = m_impl.get()] {
            beast::error_code ignored;
            impl->acceptor.close(ignored);
            impl->io.stop();
        });
    }

    unsigned short LoginServer::getPort() const
    {
        beast::error_code error;
        const tcp::endpoint endpoint = m_impl->acceptor.local_endpoint(error);
        return error ? 0 : endpoint.port();
    }
} // namespace metaverse
