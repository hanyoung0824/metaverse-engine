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
        if (!connection)
        {
            realtimenet::logError("Database job failed: not connected");
            return false;
        }

        try
        {
            pqxx::work work(*connection);
            body(work);
            work.commit();
            return true;
        }
        catch (const pqxx::broken_connection &e)
        {
            // 다음 작업 전에 다시 접속함. 커밋됐는지 알 수 없으므로 이 작업은 다시 실행하지 않음
            realtimenet::logError("Database connection lost: ", e.what());
            m_connection.reset();
            return false;
        }
        catch (const std::exception &e)
        {
            realtimenet::logError("Database job failed: ", e.what());
            return false;
        }
    }
} // namespace metaverse
