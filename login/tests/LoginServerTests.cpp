// 로그인 서버를 띄우고 HTTP로 게스트, 구글 로그인, 계정 연동, 입장권, 로그아웃을 확인함
// 계정은 DB에 있으므로 METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀

#include "Accounts.hpp"
#include "LoginServer.hpp"
#include "TestJwt.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>

#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <thread>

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

    namespace beast = boost::beast;
    namespace http = beast::http;

    struct Reply
    {
        int status = 0;
        nlohmann::json body;
        std::string setCookie;
    };

    // 브라우저처럼 쿠키 하나를 들고 요청을 보냄
    class Browser
    {
    public:
        explicit Browser(unsigned short port) : m_port(port) {}

        Reply get(const std::string &path)
        {
            return send(http::verb::get, path, "", "");
        }

        Reply post(const std::string &path, const nlohmann::json &body = nlohmann::json::object(),
                   const std::string &contentType = "application/json")
        {
            return send(http::verb::post, path, body.dump(), contentType);
        }

        std::string cookie;

    private:
        Reply send(http::verb method, const std::string &path, const std::string &body, const std::string &type)
        {
            boost::asio::io_context io;
            beast::tcp_stream stream(io);
            stream.connect(boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), m_port));

            http::request<http::string_body> request(method, path, 11);
            request.set(http::field::host, "127.0.0.1");

            if (!cookie.empty())
            {
                request.set(http::field::cookie, "other=1; metaverse_login=" + cookie);
            }

            if (method == http::verb::post)
            {
                request.set(http::field::content_type, type);
                request.body() = body;
                request.prepare_payload();
            }

            http::write(stream, request);
            beast::flat_buffer buffer;
            http::response<http::string_body> response;
            http::read(stream, buffer, response);

            Reply reply;
            reply.status = static_cast<int>(response.result_int());
            reply.body = nlohmann::json::parse(response.body(), nullptr, false);
            reply.setCookie = std::string(response[http::field::set_cookie]);

            // Set-Cookie의 값을 들고 있음. Max-Age=0이면 지움
            if (const auto start = reply.setCookie.find("metaverse_login="); start != std::string::npos)
            {
                const std::size_t valueStart = start + std::string("metaverse_login=").size();
                cookie = reply.setCookie.substr(valueStart, reply.setCookie.find(';') - valueStart);
            }

            return reply;
        }

        unsigned short m_port;
    };

    std::string uniqueSuffix()
    {
        std::mt19937 random(std::random_device{}());
        return std::to_string(100000 + random() % 900000);
    }

    // 게임 서버가 하는 일. 입장권을 쓰고 계정을 받음
    std::optional<metaverse::accounts::Account> redeem(const std::string &url, const std::string &ticket)
    {
        pqxx::connection connection(url);
        pqxx::work work(connection);
        auto account = metaverse::accounts::redeemTicket(work, ticket);
        work.commit();
        return account;
    }
} // namespace

int main()
{
    const char *databaseUrl = std::getenv("METAVERSE_TEST_DATABASE_URL");

    if (!databaseUrl || !*databaseUrl)
    {
        std::cout << "skipped: METAVERSE_TEST_DATABASE_URL is not set\n";
        return 77;
    }

    const std::string clientId = "test-client.apps.googleusercontent.com";
    const testjwt::Signer google("test-key");
    const std::string suffix = uniqueSuffix();

    metaverse::LoginSettings settings;
    settings.port = 0;
    settings.accountDatabaseUrl = databaseUrl;
    settings.googleClientId = clientId;
    metaverse::LoginServer server(settings);
    server.useGoogleKeys(nlohmann::json{{"keys", {google.jwk()}}}.dump());
    CHECK(server.start());
    std::thread serverThread([&] { server.run(); });
    const unsigned short port = server.getPort();

    // 로그인 전, 잘못된 요청
    Browser guest(port);
    CHECK(guest.get("/auth/me").status == 401);
    CHECK(guest.post("/auth/ticket").status == 401);
    CHECK(guest.post("/auth/guest", {}, "text/plain").status == 415);
    CHECK(guest.get("/auth/guest").status == 405);
    CHECK(guest.get("/auth/nothing").status == 404);

    // 새 게스트: 쿠키를 받고, 그 쿠키로 내 계정을 봄
    const Reply created = guest.post("/auth/guest");
    CHECK(created.status == 200);
    CHECK(created.body["account"]["provider"] == 0);
    CHECK(created.setCookie.find("HttpOnly") != std::string::npos);
    CHECK(created.setCookie.find("SameSite=Strict") != std::string::npos);
    CHECK(created.setCookie.find("Path=/auth") != std::string::npos);
    CHECK(!guest.cookie.empty());
    const std::string guestId = created.body["account"]["userId"];
    CHECK(guest.get("/auth/me").body["account"]["userId"] == guestId);

    // 입장권은 한 번만 쓸 수 있음
    const Reply ticket = guest.post("/auth/ticket");
    CHECK(ticket.status == 200);
    const auto redeemed = redeem(databaseUrl, ticket.body["ticket"]);
    CHECK(redeemed && std::to_string(redeemed->userId) == guestId);
    CHECK(!redeem(databaseUrl, ticket.body["ticket"]));
    CHECK(!redeem(databaseUrl, "unknown"));

    // 구글 로그인: 처음이면 새 계정, 다시 하면 같은 계정. 대상이 다르면 거절
    const std::string googleToken = google.sign(testjwt::googlePayload(clientId, "login-google-" + suffix));
    Browser googleBrowser(port);
    const Reply googleFirst = googleBrowser.post("/auth/social", {{"provider", 1}, {"credential", googleToken}});
    CHECK(googleFirst.status == 200);
    CHECK(googleFirst.body["account"]["provider"] == 1);
    Browser googleAgain(port);
    CHECK(googleAgain.post("/auth/social", {{"provider", 1}, {"credential", googleToken}}).body["account"]["userId"] ==
          googleFirst.body["account"]["userId"]);
    const std::string otherAudience = google.sign(testjwt::googlePayload("someone-else", "x-" + suffix));
    CHECK(Browser(port).post("/auth/social", {{"provider", 1}, {"credential", otherAudience}}).status == 401);
    CHECK(Browser(port).post("/auth/social", {{"provider", 0}, {"credential", googleToken}}).status == 400);
    CHECK(Browser(port).post("/auth/social", {{"credential", googleToken}}).status == 400);

    // 연동: 게스트 계정이 구글 계정으로 바뀌고 쿠키는 그대로 씀. 다시 연동하거나 남의 구글 계정이면 거절
    const std::string linkToken = google.sign(testjwt::googlePayload(clientId, "login-linked-" + suffix));
    CHECK(Browser(port).post("/auth/link", {{"provider", 1}, {"credential", linkToken}}).status == 401);
    const Reply linked = guest.post("/auth/link", {{"provider", 1}, {"credential", linkToken}});
    CHECK(linked.status == 200);
    CHECK(linked.body["account"]["userId"] == guestId);
    CHECK(linked.body["account"]["provider"] == 1);
    CHECK(guest.get("/auth/me").body["account"]["provider"] == 1);
    CHECK(guest.post("/auth/link", {{"provider", 1}, {"credential", linkToken}}).body["error"] == "NotGuest");
    Browser anotherGuest(port);
    anotherGuest.post("/auth/guest");
    CHECK(anotherGuest.post("/auth/link", {{"provider", 1}, {"credential", linkToken}}).body["error"] ==
          "AccountInUse");
    Browser byGoogle(port);
    CHECK(byGoogle.post("/auth/social", {{"provider", 1}, {"credential", linkToken}}).body["account"]["userId"] ==
          guestId);

    // 로그아웃하면 쿠키가 지워지고 그 토큰은 더는 쓸 수 없음
    const std::string oldCookie = guest.cookie;
    const Reply logout = guest.post("/auth/logout");
    CHECK(logout.status == 200);
    CHECK(logout.setCookie.find("Max-Age=0") != std::string::npos);
    CHECK(guest.cookie.empty());
    guest.cookie = oldCookie;
    CHECK(guest.get("/auth/me").status == 401);

    server.stop();
    serverThread.join();

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
