// DB 스레드와 콜백 전달을 실제 PostgreSQL로 확인함
// METAVERSE_TEST_SERVICE_DATABASE_URL(서비스 DB, database/service.sql)이 없으면 건너뜀 (개발용 DB: deploy/dev/start.sh 또는 deploy/dev에서 docker compose up -d)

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

    // 이번 실행에서만 쓰는 계정 id. 서비스 DB에 지난 실행의 행이 남아 있을 수 있음
    long long uniqueAccountId()
    {
        return std::chrono::system_clock::now().time_since_epoch() / std::chrono::microseconds(1) * 16 + 1;
    }

    void playerRoundTrip(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        const long long accountId = uniqueAccountId();
        std::optional<bool> inserted;
        std::optional<std::optional<long long>> found;

        database.execute(
            [accountId](pqxx::work &work) {
                work.exec("INSERT INTO players (account_id) VALUES ($1)", pqxx::params{accountId});
            },
            [&](bool succeeded) { inserted = succeeded; });

        database.execute(
            [accountId](pqxx::work &work) {
                return work.query_value<long long>("SELECT account_id FROM players WHERE account_id = $1",
                                                   pqxx::params{accountId});
            },
            [&](std::optional<long long> id) { found = id; });

        CHECK(callbacks.pumpUntil([&] { return inserted && found; }));
        CHECK(inserted.value_or(false));
        CHECK(found && found->has_value());

        std::optional<std::optional<long long>> remaining;
        database.execute(
            [accountId](pqxx::work &work) {
                work.exec("DELETE FROM players WHERE account_id = $1", pqxx::params{accountId});
                return work.query_value<long long>("SELECT count(*) FROM players WHERE account_id = $1",
                                                   pqxx::params{accountId});
            },
            [&](std::optional<long long> count) { remaining = count; });

        CHECK(callbacks.pumpUntil([&] { return remaining.has_value(); }));
        CHECK(*remaining == 0LL);
    }

    // 같은 계정은 한 행, 닉네임은 서비스 안에서 유일함. DB가 막음
    void playerRules(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        const long long first = uniqueAccountId();
        const std::string nickname = "r" + std::to_string(first % 100000000);
        std::optional<std::vector<bool>> accepted;

        database.execute(
            [first, nickname](pqxx::work &work) {
                const auto tryInsert = [&](long long accountId, const std::string &name) {
                    try
                    {
                        pqxx::subtransaction attempt(work);
                        attempt.exec("INSERT INTO players (account_id, nickname) VALUES ($1, $2)",
                                     pqxx::params{accountId, name});
                        attempt.commit();
                        return true;
                    }
                    catch (const pqxx::sql_error &)
                    {
                        return false;
                    }
                };

                std::vector<bool> results{tryInsert(first, nickname), tryInsert(first, nickname + "x"),
                                          tryInsert(first + 1, nickname), tryInsert(first + 1, nickname + "y")};
                work.exec("DELETE FROM players WHERE account_id IN ($1, $2)", pqxx::params{first, first + 1});
                return results;
            },
            [&](std::optional<std::vector<bool>> results) { accepted = results.value_or(std::vector<bool>{}); });

        CHECK(callbacks.pumpUntil([&] { return accepted.has_value(); }));
        CHECK((*accepted == std::vector<bool>{true, false, false, true}));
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

    // DB가 연결을 끊은 뒤(DB 재시작 등) 첫 작업도 다시 접속해 성공함
    void reconnectsAfterConnectionLoss(const std::string &url)
    {
        CallbackQueue callbacks;
        metaverse::Database database(callbacks.poster());
        CHECK(database.start(url));

        std::optional<std::optional<int>> pid;
        database.execute([](pqxx::work &work) { return work.query_value<int>("SELECT pg_backend_pid()"); },
                         [&](std::optional<int> value) { pid = value; });
        CHECK(callbacks.pumpUntil([&] { return pid.has_value(); }));
        CHECK(pid && *pid);

        if (!pid || !*pid)
        {
            return;
        }

        // 다른 연결에서 DB 스레드의 연결을 끊음
        {
            pqxx::connection other(url);
            pqxx::work work(other);
            CHECK(work.query_value<bool>("SELECT pg_terminate_backend($1)", pqxx::params{**pid}));
            work.commit();
        }

        std::optional<std::optional<int>> value;
        database.execute([](pqxx::work &work) { return work.query_value<int>("SELECT 7"); },
                         [&](std::optional<int> result) { value = result; });
        CHECK(callbacks.pumpUntil([&] { return value.has_value(); }));
        CHECK(value && *value == std::optional<int>(7));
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
    const char *url = std::getenv("METAVERSE_TEST_SERVICE_DATABASE_URL");

    if (!url || !*url)
    {
        std::cout << "skipped: METAVERSE_TEST_SERVICE_DATABASE_URL is not set\n";
        return exitSkipped;
    }

    startFailsWithBadUrl();
    valueAndOrder(url);
    playerRoundTrip(url);
    playerRules(url);
    failedJobDoesNotStopQueue(url);
    reconnectsAfterConnectionLoss(url);
    stopRunsRemainingJobs(url);

    if (failures == 0)
    {
        std::cout << "all tests passed\n";
    }

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
