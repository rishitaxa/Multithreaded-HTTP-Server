#include "thread_pool.hpp"
#include "logger.hpp"

// ============================================================
//  ThreadPool implementation
//
//  The worker_loop() function is THE heart of the thread pool.
//  Every worker thread runs this function forever (until stop_).
//
//  The condition_variable dance:
//    cv.wait(lock, predicate) is equivalent to:
//      while (!predicate()) {
//          cv.wait(lock);  // atomically: unlock + sleep
//      }
//    After wait() returns, the lock is re-acquired.
//
//  WHY the predicate? To handle spurious wakeups.
//  Spurious wakeups are real: the kernel can wake a thread even
//  without notify_one() being called (POSIX allows this). The
//  predicate ensures we don't dequeue from an empty queue.
// ============================================================

ThreadPool::ThreadPool(std::size_t num_threads) {
    LOG_INFO("ThreadPool: starting " << num_threads << " worker threads");

    // Reserve to avoid reallocations during push_back
    // (reallocating a vector of threads would try to copy threads — not allowed)
    workers_.reserve(num_threads);

    for (std::size_t i = 0; i < num_threads; ++i) {
        // std::thread constructor: takes a callable and its arguments.
        // Here we bind the member function worker_loop to this instance.
        // emplace_back constructs in-place (no move needed).
        workers_.emplace_back([this, i]() {
            LOG_DEBUG("Worker thread " << i << " started (tid=" <<
                      std::this_thread::get_id() << ")");
            worker_loop();
            LOG_DEBUG("Worker thread " << i << " exiting");
        });
    }
}

ThreadPool::~ThreadPool() {
    LOG_INFO("ThreadPool: initiating shutdown...");

    {
        // Set stop flag under the lock.
        // Without the lock, a worker might check stop_ just before
        // we set it, then go to sleep just after — it would never wake up.
        std::unique_lock<std::mutex> lock(queue_mutex_);
        stop_ = true;
    }

    // Wake ALL workers. Each one will check stop_ and exit.
    // notify_one() would be insufficient: if there are 4 sleeping workers,
    // we need to wake all 4.
    condition_.notify_all();

    // Wait for each thread to finish its current task and exit.
    // join() blocks until the thread's function returns.
    // Without join(), the thread would become "detached" and the
    // OS would kill it when our process exits — potentially mid-task.
    for (auto& t : workers_) {
        if (t.joinable()) {
            t.join();
        }
    }

    LOG_INFO("ThreadPool: all workers shut down. "
             << task_queue_.size() << " tasks dropped.");
}

void ThreadPool::enqueue(std::function<void()> task) {
    {
        std::unique_lock<std::mutex> lock(queue_mutex_);
        if (stop_) return;  // Silently drop tasks after shutdown
        task_queue_.emplace(std::move(task));  // move into queue (cheaper than copy)
    }
    condition_.notify_one();
}

void ThreadPool::worker_loop() {
    // This loop runs for the lifetime of the thread.
    while (true) {
        std::function<void()> task;

        {
            // --- Critical section: dequeue one task ---
            // unique_lock (vs lock_guard) allows manual unlock and
            // is required by condition_variable::wait().
            std::unique_lock<std::mutex> lock(queue_mutex_);

            // Sleep until there's work to do OR we're shutting down.
            // This is the "blocking" in our blocking thread pool.
            // The thread uses zero CPU while sleeping here.
            //
            // wait() atomically: releases the lock + suspends the thread
            // When notified: re-acquires the lock + re-checks predicate
            condition_.wait(lock, [this] {
                return stop_ || !task_queue_.empty();
            });

            // Check stop first: drain mode — don't pick up new tasks
            // A production server might want to finish the queue first;
            // we exit immediately for simplicity.
            if (stop_ && task_queue_.empty()) {
                return;  // Thread exits cleanly
            }

            // Dequeue: move the task OUT of the queue (avoid copy)
            task = std::move(task_queue_.front());
            task_queue_.pop();
            // Lock is released here (end of scope)
        }

        // --- Execute OUTSIDE the lock ---
        // NEVER hold the lock while executing user code.
        // If we held the lock, no other thread could dequeue while
        // we're executing a potentially slow I/O task.
        // This is the difference between correct and "correct but slow".
        try {
            task();  // Run the actual HTTP request handler
        } catch (const std::exception& e) {
            // Worker threads must never crash the server.
            // Log and continue — resilience is paramount.
            LOG_ERROR("Worker thread caught exception: " << e.what());
        } catch (...) {
            LOG_ERROR("Worker thread caught unknown exception");
        }
    }
}

std::size_t ThreadPool::queue_size() const {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return task_queue_.size();
}
