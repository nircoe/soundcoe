#include <soundcoe/core/task_thread.hpp>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        std::optional<std::chrono::steady_clock::time_point> task_thread::run_once(bool on_task_thread)
        {
            std::scoped_lock run_lock(m_run_mutex);

            // Tasks run with the queue unlocked, so a slow one never blocks a thread that posts.
            std::vector<std::function<void()>> tasks;
            {
                std::scoped_lock queue_lock(m_queue_mutex);
                // start() may have run while this caller waited for the run mutex
                if (m_running && !on_task_thread) return std::nullopt;
                tasks.swap(m_tasks);
            }

            // Many small posts would otherwise run the step once per post.
            auto run_due_step = [this]()
            {
                auto now = std::chrono::steady_clock::now();
                if (!m_step_active || now < m_next_step) return;

                m_next_step = now + m_period;
                m_step_active = m_step();
            };

            for (auto &task : tasks)
            {
                task();
                task = nullptr; // a task can hold a lot of memory, don't keep it until the batch ends
                m_step_active = true;
                run_due_step(); // a long batch must not hold the step back
            }
            run_due_step();

            if (!m_step_active) return std::nullopt;
            return m_next_step;
        }

        void task_thread::thread_loop()
        {
            while (true)
            {
                auto next_step = run_once(true);

                std::unique_lock lock(m_queue_mutex);
                auto has_work = [this]() { return m_stopping || !m_tasks.empty(); };
                if (next_step)
                    m_wake.wait_until(lock, *next_step, has_work);
                else
                    m_wake.wait(lock, has_work);

                if (m_stopping && m_tasks.empty()) return;
            }
        }

        bool task_thread::has_tasks()
        {
            std::scoped_lock lock(m_queue_mutex);

            return !m_tasks.empty();
        }

        task_thread::task_thread(std::chrono::milliseconds period, std::function<bool()> step)
            : m_step(std::move(step)), m_period(period)
        {
        }

        task_thread::~task_thread()
        {
            stop();
        }

        void task_thread::start()
        {
            std::scoped_lock lock(m_queue_mutex);
            if (m_running) return;

            m_stopping = false;
            m_thread = std::jthread([this]() { thread_loop(); });
            m_running = true; // last, because std::jthread throws when the system has no thread to give
        }

        void task_thread::post(std::function<void()> task)
        {
            {
                std::scoped_lock lock(m_queue_mutex);
                m_tasks.push_back(std::move(task));
            }
            m_wake.notify_one();
        }

        void task_thread::run_and_wait(std::function<void()> task)
        {
            bool done = false;
            post([this, &task, &done]()
            {
                task();

                // Notified under the lock, because done is gone as soon as the waiting caller returns.
                std::scoped_lock lock(m_queue_mutex);
                done = true;
                m_task_done.notify_all();
            });
            run_pending();

            std::unique_lock lock(m_queue_mutex);
            m_task_done.wait(lock, [&done]() { return done; });
        }

        void task_thread::run_pending()
        {
            {
                std::scoped_lock lock(m_queue_mutex);
                if (m_running) return;
            }
            run_once(false);
        }

        void task_thread::stop()
        {
            {
                std::scoped_lock lock(m_queue_mutex);
                m_stopping = true;
            }
            m_wake.notify_one();
            if (m_thread.joinable()) m_thread.join();

            {
                std::scoped_lock lock(m_queue_mutex);
                m_running = false;
            }

            // Also picks up a task posted between the thread's last look at the queue and the join.
            // At least once, to wait for a caller that already took tasks off the queue.
            do
            {
                run_once(false);
            } while (has_tasks());
        }
    } // namespace internal
} // namespace soundcoe
