// DB 스레드와 콜백 전달을 실제 PostgreSQL로 확인함
// METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀 (개발용 DB: docker compose up -d)

#include "metaverse/server/Database.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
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

    // CTest가 건너뜀으로 보는 종료 코드
    constexpr int exitSkipped = 77;

    // 네트워크 스레드 대신 테스트 스레드가 콜백을 꺼내 실행함
    class CallbackQueue
    {
    public:
        metaverse::Database::PostCallback poster()
        {
            return [this](std::function<void()> task) {
                std::lock_guard lock(m_mutex);
                m_tasks.push_back(std::move(task));
            };
        }

        // 조건이 맞을 때까지 콜백을 실행함. 5초 안에 맞지 않으면 false
        bool pumpUntil(const std::function<bool()> &condition)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

            while (!condition())
            {
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    return false;
                }

                std::deque<std::function<void()>> tasks;
                {
                    std::lock_guard lock(m_mutex);
                    tasks.swap(m_tasks);
                }

                for (auto &task : tasks)
                {
                    task();
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }

            return true;
        }

        std::size_t pending()
        {
            std::lock_guard lock(m_mutex);
            return m_tasks.size();
        }

    private:
        std::mutex m_mutex;
        std::deque<std::function<void()>> m_tasks;
    };

    void startFailsWithBadUrl()
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(!database.start("postgresql://nobody:wrong@127.0.0.1:1/none?connect_timeout=1"));
        CHECK(!database.isRunning());
    }

    void valueAndOrder(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        const auto testThread = std::this_thread::get_id();
        std::vector<int> results;
        bool calledOnTestThread = true;

        for (int i = 0; i < 5; ++i)
        {
            database.execute(
                [i](pqxx::work &work) { return work.query_value<int>("SELECT " + std::to_string(i) + " + 1"); },
                [&](std::optional<int> value) {
                    calledOnTestThread = calledOnTestThread && std::this_thread::get_id() == testThread;
                    results.push_back(value.value_or(-1));
                });
        }

        CHECK(callbacks.pumpUntil([&] { return results.size() == 5; }));
        CHECK((results == std::vector<int>{1, 2, 3, 4, 5}));
        CHECK(calledOnTestThread);
    }

    void accountRoundTrip(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        const std::string nickname =
            "dbtest-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::optional<bool> inserted;
        std::optional<std::optional<long long>> found;

        database.execute(
            [nickname](pqxx::work &work) {
                const long long id = work.query_value<long long>(
                    "INSERT INTO accounts (nickname) VALUES ($1) RETURNING account_id", pqxx::params{nickname});
                work.exec("INSERT INTO auth_identities (provider, subject, account_id) VALUES ('google', $1, $2)",
                          pqxx::params{nickname, id});
            },
            [&](bool succeeded) { inserted = succeeded; });

        database.execute(
            [nickname](pqxx::work &work) {
                return work.query_value<long long>(
                    "SELECT a.account_id FROM auth_identities i JOIN accounts a USING (account_id) "
                    "WHERE i.provider = 'google' AND i.subject = $1",
                    pqxx::params{nickname});
            },
            [&](std::optional<long long> id) { found = id; });

        CHECK(callbacks.pumpUntil([&] { return inserted && found; }));
        CHECK(inserted.value_or(false));
        CHECK(found && found->has_value());

        // 지운 계정의 소셜 연결도 함께 지워짐 (ON DELETE CASCADE)
        std::optional<std::optional<long long>> remaining;
        database.execute(
            [nickname](pqxx::work &work) {
                work.exec("DELETE FROM accounts WHERE nickname = $1", pqxx::params{nickname});
                return work.query_value<long long>("SELECT count(*) FROM auth_identities WHERE subject = $1",
                                                   pqxx::params{nickname});
            },
            [&](std::optional<long long> count) { remaining = count; });

        CHECK(callbacks.pumpUntil([&] { return remaining.has_value(); }));
        CHECK(*remaining == 0LL);
    }

    // 모르는 로그인 방식, 한 계정에 같은 방식 두 번은 DB가 막음
    void identityRules(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        const std::string subject =
            "rules-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::optional<std::vector<bool>> accepted;

        database.execute(
            [subject](pqxx::work &work) {
                const long long id =
                    work.query_value<long long>("INSERT INTO accounts DEFAULT VALUES RETURNING account_id");
                const auto tryInsert = [&](const std::string &provider, const std::string &value) {
                    try
                    {
                        pqxx::subtransaction attempt(work);
                        attempt.exec("INSERT INTO auth_identities (provider, subject, account_id) VALUES ($1, $2, $3)",
                                     pqxx::params{provider, value, id});
                        attempt.commit();
                        return true;
                    }
                    catch (const pqxx::sql_error &)
                    {
                        return false;
                    }
                };

                std::vector<bool> results{tryInsert("google", subject), tryInsert("google", subject + "-2"),
                                          tryInsert("guest", subject), tryInsert("no-such-provider", subject)};
                work.exec("DELETE FROM accounts WHERE account_id = $1", pqxx::params{id});
                return results;
            },
            [&](std::optional<std::vector<bool>> results) { accepted = results.value_or(std::vector<bool>{}); });

        CHECK(callbacks.pumpUntil([&] { return accepted.has_value(); }));
        CHECK((*accepted == std::vector<bool>{true, false, true, false}));
    }

    void failedJobDoesNotStopQueue(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        std::optional<bool> failed;
        std::optional<std::optional<int>> next;

        database.execute([](pqxx::work &work) { work.exec("SELECT * FROM no_such_table"); },
                         [&](bool succeeded) { failed = succeeded; });
        database.execute([](pqxx::work &work) { return work.query_value<int>("SELECT 7"); },
                         [&](std::optional<int> value) { next = value; });

        CHECK(callbacks.pumpUntil([&] { return failed && next; }));
        CHECK(failed == false);
        CHECK(*next == std::optional<int>(7));
    }

    void stopRunsRemainingJobs(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        std::atomic<int> done{0};

        for (int i = 0; i < 20; ++i)
        {
            database.execute([&](pqxx::work &work) {
                work.exec("SELECT pg_sleep(0.001)");
                ++done;
            });
        }

        database.stop();
        CHECK(done == 20);
        CHECK(!database.isRunning());

        // 멈춘 뒤 넣은 작업은 실행하지 않고 콜백도 부르지 않음
        bool called = false;
        database.execute([](pqxx::work &) {}, [&](bool) { called = true; });
        CHECK(callbacks.pending() == 0);
        CHECK(!called);
        CHECK(!database.start(url));
    }
} // namespace

int main()
{
    const char *url = std::getenv("METAVERSE_TEST_DATABASE_URL");

    if (!url || !*url)
    {
        std::cout << "skipped: METAVERSE_TEST_DATABASE_URL is not set\n";
        return exitSkipped;
    }

    startFailsWithBadUrl();
    valueAndOrder(url);
    accountRoundTrip(url);
    identityRules(url);
    failedJobDoesNotStopQueue(url);
    stopRunsRemainingJobs(url);

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
