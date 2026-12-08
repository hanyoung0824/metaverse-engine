#pragma once

#include <pqxx/pqxx>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

namespace metaverse
{
    // PostgreSQL 작업을 DB 스레드 하나에서 차례로 실행함. 네트워크 스레드가 DB를 기다리며 멈추지 않게 함
    // 작업(job)은 DB 스레드에서 트랜잭션 안에서 실행되고, 예외 없이 끝나면 커밋함
    // 콜백(callback)은 postCallback으로 넘겨 네트워크 스레드에서 실행하므로 User 등을 잠금 없이 만질 수 있음
    class Database
    {
    public:
        // 콜백을 네트워크 스레드로 넘기는 함수. 어느 스레드에서든 부를 수 있어야 함 (Server::post)
        using PostCallback = std::function<void(std::function<void()>)>;

    public:
        explicit Database(PostCallback postCallback);

        // stop()을 부름
        ~Database();

        Database(const Database &) = delete;
        Database &operator=(const Database &) = delete;

        // 부른 스레드에서 접속을 확인한 뒤 DB 스레드를 시작함. 실패하면 이유를 표준 오류로 출력하고 false
        // 한 번만 부를 수 있음
        bool start(std::string connectionString);

        // 남은 작업을 모두 실행한 뒤 DB 스레드를 끝냄. 여러 번 불러도 됨
        // 서버가 멈춘 뒤라면 콜백은 실행되지 않고 버려짐
        void stop();

        bool isRunning() const
        {
            return m_thread.joinable();
        }

        // job(pqxx::work&)을 DB 스레드에서 실행하고, 끝나면 callback을 네트워크 스레드에서 실행함
        // job이 R을 반환하면 callback(std::optional<R>), void면 callback(bool). 실패하면 nullopt 또는 false
        // 실패 이유는 DB 스레드에서 로그로 남김. 연결이 끊겼으면 다음 작업 전에 다시 접속함
        template <typename Job, typename Callback> void execute(Job job, Callback callback)
        {
            using Result = std::invoke_result_t<Job &, pqxx::work &>;

            enqueue([this, job = std::move(job), callback = std::move(callback)](pqxx::connection *connection) mutable {
                if constexpr (std::is_void_v<Result>)
                {
                    const bool succeeded = runTransaction(connection, [&](pqxx::work &work) { job(work); });
                    m_postCallback([callback = std::move(callback), succeeded]() mutable { callback(succeeded); });
                }
                else
                {
                    std::optional<Result> result;
                    runTransaction(connection, [&](pqxx::work &work) { result.emplace(job(work)); });
                    m_postCallback(
                        [callback = std::move(callback), result = std::move(result)]() mutable {
                            callback(std::move(result));
                        });
                }
            });
        }

        // 결과가 필요 없는 작업 (옵션 저장 등)
        template <typename Job> void execute(Job job)
        {
            enqueue([this, job = std::move(job)](pqxx::connection *connection) mutable {
                runTransaction(connection, [&](pqxx::work &work) { job(work); });
            });
        }

    private:
        // 연결할 수 없으면 nullptr을 받아 실패로 처리함
        using Task = std::function<void(pqxx::connection *)>;

        // 멈춘 뒤 넣은 작업은 로그를 남기고 버림
        void enqueue(Task task);

        void runThread();

        // 연결이 없거나 끊겼으면 다시 접속함. 실패하면 false
        bool ensureConnected();

        // 실패하면 로그를 남기고 false. connection이 nullptr이면 바로 실패
        bool runTransaction(pqxx::connection *connection, const std::function<void(pqxx::work &)> &body);

    private:
        const PostCallback m_postCallback;
        std::string m_connectionString;
        // DB 스레드에서만 씀
        std::unique_ptr<pqxx::connection> m_connection;

        std::mutex m_mutex;
        std::condition_variable m_wake;
        std::deque<Task> m_tasks;
        bool m_stopping = false;
        std::thread m_thread;
    };
} // namespace metaverse
