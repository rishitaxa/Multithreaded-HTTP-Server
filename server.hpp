#pragma once

#include <atomic>
#include <csignal>
#include <memory>

#include "config.hpp"
#include "socket.hpp"
#include "thread_pool.hpp"
#include "logger.hpp"

// ============================================================
//  Server — Top-level orchestrator
//
//  Owns:
//    - The listening socket (single)
//    - The thread pool (shared across all connections)
//    - The configuration
//
//  The accept loop (run()) is intentionally simple:
//    1. Accept a connection → get a new Socket
//    2. Enqueue a handler lambda to the thread pool
//    3. Repeat forever
//
//  The accept loop itself runs on the MAIN thread.
//  The handler lambda captures the Socket by move — transferring
//  ownership from the main thread to the worker thread.
//  This is safe because Socket is move-only (no shared state).
//
//  Signal Handling:
//  SIGINT (Ctrl+C) and SIGTERM (kill) should trigger graceful shutdown:
//    1. Stop accepting new connections
//    2. Let in-progress requests complete
//    3. Destroy the thread pool (waits for workers to finish)
//    4. Close the listening socket
//
//  We use a global atomic flag checked in the accept loop.
//  Signals are inherently asynchronous — they can interrupt any
//  syscall. The kernel sets errno=EINTR on interrupted syscalls.
// ============================================================

class Server {
public:
    explicit Server(const ServerConfig& config);
    ~Server() = default;

    // Blocking: runs the accept loop until shutdown signal.
    void run();

    // Signal the server to stop (can be called from signal handler
    // or another thread). Thread-safe.
    void shutdown();

    // Returns true if the server is running
    bool running() const { return running_; }

private:
    void accept_loop();

    ServerConfig              config_;
    Socket                    listen_socket_;
    std::unique_ptr<ThreadPool> thread_pool_;
    std::atomic<bool>         running_{false};
};
