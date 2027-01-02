#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace soundcoe
{
    namespace internal
    {
        /**
         * Runs posted tasks in order, plus a step that repeats while it has work. Any thread may post. start() and
         * stop() must not run at the same time as each other, and a task must not call run_and_wait(), run_pending()
         * or stop() of its own task_thread.
         */
        class task_thread
        {
            std::function<bool()> m_step;
            std::vector<std::function<void()>> m_tasks;
            std::chrono::steady_clock::time_point m_next_step;
            std::chrono::milliseconds m_period;
            std::jthread m_thread;
            std::condition_variable m_wake;
            std::condition_variable m_task_done;
            std::mutex m_queue_mutex; // guards m_tasks, m_running and m_stopping
            std::mutex m_run_mutex;   // held while tasks run, taken before m_queue_mutex
            bool m_step_active = false;
            bool m_running = false;
            bool m_stopping = false;

            // Returns when the step has to run again, or nothing while it is idle.
            std::optional<std::chrono::steady_clock::time_point> run_once(bool on_task_thread);
            void thread_loop();
            [[nodiscard]] bool has_tasks();

        public:
            // step returns true while it needs to run again after period.
            task_thread(std::chrono::milliseconds period, std::function<bool()> step);
            ~task_thread();

            task_thread(const task_thread &) = delete;
            task_thread &operator=(const task_thread &) = delete;

            // Without it, tasks run on the caller in run_pending().
            void start();
            void post(std::function<void()> task);
            void run_and_wait(std::function<void()> task);
            // Does nothing while the thread runs.
            void run_pending();
            // Finishes the queued tasks, then joins. Later tasks stay queued for the next start() or run_pending().
            void stop();
        };
    } // namespace internal
} // namespace soundcoe
