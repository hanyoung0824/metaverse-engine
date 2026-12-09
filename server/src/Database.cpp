#include "metaverse/server/Database.hpp"

#include "realtimenet/utility/Log.hpp"

#include <exception>
#include <iostream>

namespace metaverse
{
    Database::Database(PostCallback postCallback) : m_postCallback(std::move(postCallback)) {}

    Database::~Database()
    {
        stop();
    }

    bool Database::start(std::string connectionString)
    {
        if (isRunning() || m_stopping)
        {
            std::cerr << "Database can only be started once\n";
            return false;
        }

        m_connectionString = std::move(connectionString);

        // 서버 run() 전이라 로그가 아직 시작되지 않았을 수 있어 표준 오류로 출력함
        try
        {
            m_connection = std::make_unique<pqxx::connection>(m_connectionString);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Database connection failed: " << e.what() << '\n';
            return false;
        }

        m_thread = std::thread([this] { runThread(); });
        return true;
    }

    void Database::stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
        }

        m_wake.notify_one();

        if (m_thread.joinable())
        {
            m_thread.join();
        }

        m_connection.reset();
    }

    void Database::enqueue(Task task)
    {
        {
            std::lock_guard lock(m_mutex);

            if (m_stopping || !m_thread.joinable())
            {
                realtimenet::logError("Database is not running, dropped a job");
                return;
            }

            m_tasks.push_back(std::move(task));
        }

        m_wake.notify_one();
    }

    void Database::runThread()
    {
        while (true)
        {
            Task task;

            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return m_stopping || !m_tasks.empty(); });

                // 멈추라고 해도 남은 작업은 마저 실행함 (저장이 빠지지 않게)
                if (m_tasks.empty())
                {
                    return;
                }

                task = std::move(m_tasks.front());
                m_tasks.pop_front();
            }

            // 접속하지 못해도 작업을 부르는 이유는 콜백에 실패를 알려야 해서
            task(ensureConnected() ? m_connection.get() : nullptr);
        }
    }

    bool Database::ensureConnected()
    {
        if (m_connection && m_connection->is_open())
        {
            return true;
        }

        try
        {
            m_connection = std::make_unique<pqxx::connection>(m_connectionString);
            return true;
        }
        catch (const std::exception &e)
        {
            realtimenet::logError("Database connection failed: ", e.what());
            m_connection.reset();
            return false;
        }
    }

    bool Database::runTransaction(pqxx::connection *connection, const std::function<void(pqxx::work &)> &body)
    {
        // 끊긴 연결은 실제로 써 봐야 알 수 있음. DB를 다시 띄운 직후 첫 작업이 늘 실패하지 않도록
        // 커밋 전에 끊겼으면 다시 접속해 한 번 더 실행함 (커밋 전이면 DB가 트랜잭션을 되돌렸으므로 안전함)
        for (int attempt = 0;; ++attempt)
        {
            if (!connection)
            {
                realtimenet::logError("Database job failed: not connected");
                return false;
            }

            bool committing = false;

            try
            {
                pqxx::work work(*connection);
                body(work);
                committing = true;
                work.commit();
                return true;
            }
            catch (const pqxx::broken_connection &e)
            {
                m_connection.reset();

                // 커밋하다 끊겼으면 반영됐는지 알 수 없으므로 다시 실행하지 않음
                if (committing || attempt > 0)
                {
                    realtimenet::logError("Database connection lost: ", e.what());
                    return false;
                }

                realtimenet::logWarning("Database connection lost, reconnecting: ", e.what());
                connection = ensureConnected() ? m_connection.get() : nullptr;
            }
            catch (const pqxx::in_doubt_error &e)
            {
                realtimenet::logError("Database commit result unknown: ", e.what());
                m_connection.reset();
                return false;
            }
            catch (const std::exception &e)
            {
                realtimenet::logError("Database job failed: ", e.what());
                return false;
            }
        }
    }
} // namespace metaverse
