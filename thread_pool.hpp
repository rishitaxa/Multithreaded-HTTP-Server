#pragma once

#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>
#include <atomic>
#include <stdexcept>

// ============================================================
//  ThreadPool — Fixed-size worker thread pool
//
//  WHY a thread pool instead of spawning a new thread per request?
//
//  Thread creation is EXPENSIVE:
//    - Kernel must allocate stack memory (default 8MB on Linux!)
//    - Kernel creates kernel-level scheduling structures
//    - ~50-100 microseconds per thread creation
//    - At 10,000 req/s, that's 500ms-1s wasted on thread creation alone
//
//  Thread pools solve this by:
//    1. Creating N threads once at startup
//    2. Keeping them alive (blocking on condition_variable when idle)
//    3. Assigning work via a shared queue
//    4. Worker threads pick up tasks and loop back when done
//
//  This is the classic Producer-Consumer pattern:
//    - Main thread (accept loop) = producer (enqueues tasks)
//    - Worker threads = consumers (dequeue and execute tasks)
//
//  THE CONCURRENCY PRIMITIVES:
//
//  std::mutex:
//    - Binary lock — only one thread can hold it at a time
//    - All other threads trying to lock() will block (sleep)
//    - The kernel's futex (fast userspace mutex) makes uncontested
//      acquire/release extremely fast (~10ns) — no syscall needed
//      if the mutex is uncontested (CAS in user space)
//
//  std::condition_variable:
//    - Allows threads to SLEEP until a condition is true
//    - More efficient than spin-waiting (burning CPU in a loop)
//    - Works in conjunction with a mutex
//    - cv.wait(lock, pred): atomically releases lock + sleeps
//    - cv.notify_one():     wakes ONE waiting thread
//    - cv.notify_all():     wakes ALL waiting threads
//
//  Race Conditions:
//    Without locks, two threads modifying the same queue would
//    corrupt memory (UB). The mutex ensures only one thread
//    touches the queue at a time.
//
//  Deadlocks:
//    Two threads each hold a lock the other needs → infinite wait.
//    We avoid this by: always acquiring locks in the same order,
//    and never holding a lock while calling user code.
//
//  Design: We use std::function<void()> as the task type.
//  This is a type-erased callable — it can hold lambdas, function
//  pointers, or bound member functions. The overhead of std::function
//  (~50ns for construction) is negligible compared to I/O costs.
// ============================================================

class ThreadPool {
public:
    // Create pool with `num_threads` workers.
    // Starts all threads immediately — they block waiting for work.
    explicit ThreadPool(std::size_t num_threads);

    // Graceful shutdown:
    //   1. Signal all threads to stop
    //   2. Wake them up (they might be sleeping)
    //   3. Wait for all to finish their current task
    ~ThreadPool();

    // Submit a task to the pool.
    // Returns immediately — the task runs asynchronously on a worker.
    // Thread-safe: can be called from any thread.
    //
    // We use a template + perfect forwarding to accept any callable.
    // std::future<T> lets the caller wait for a result if needed.
    template<typename F, typename... Args>
    auto submit(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<F, Args...>>
    {
        using ReturnType = std::invoke_result_t<F, Args...>;

        // std::packaged_task wraps a callable and allows future-based
        // result retrieval. We wrap in shared_ptr because tasks must
        // be copyable (std::function requirement) but packaged_task is not.
        auto task = std::make_shared<std::packaged_task<ReturnType()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...)
        );

        std::future<ReturnType> result = task->get_future();

        {
            // Lock scope: only hold the lock while modifying the queue
            std::unique_lock<std::mutex> lock(queue_mutex_);

            if (stop_) {
                throw std::runtime_error("ThreadPool: submit() called after shutdown");
            }

            // Enqueue: wrap in a void() lambda so the queue is homogeneous
            task_queue_.emplace([task]() { (*task)(); });
        }

        // Notify exactly one sleeping worker.
        // notify_one() is outside the lock — this is intentional:
        // holding the lock during notify can cause "hurry up and wait"
        // where the notified thread immediately blocks trying to acquire
        // the lock we're still holding.
        condition_.notify_one();

        return result;
    }

    // Submit without caring about the return value (most common for requests)
    void enqueue(std::function<void()> task);

    // Diagnostics
    std::size_t queue_size() const;
    std::size_t thread_count() const { return workers_.size(); }
    bool        stopped() const      { return stop_; }

private:
    // Worker thread function — each thread runs this loop forever
    void worker_loop();

    std::vector<std::thread>          workers_;
    std::queue<std::function<void()>> task_queue_;

    // Synchronization
    mutable std::mutex                queue_mutex_;
    std::condition_variable           condition_;

    // std::atomic<bool>: reads/writes are lock-free and visible
    // across threads without needing a mutex.
    // Using bool stop_ without atomic would be a data race (UB).
    std::atomic<bool>                 stop_{false};
};
