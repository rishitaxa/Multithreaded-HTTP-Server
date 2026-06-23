#include "server.hpp"
#include "connection_handler.hpp"
#include <arpa/inet.h>

// ============================================================
//  Server implementation
//
//  The accept loop is the entry point for all connections.
//  Everything downstream (parsing, file I/O, response) runs
//  on worker threads — the main thread only does accept().
//
//  Why keep the main thread for accept() only?
//    - accept() is fast (~1-2 μs per call)
//    - It's the natural bottleneck — one TCP SYN at a time (roughly)
//    - Keeping it single-threaded avoids thundering herd
//    - Worker threads can focus on I/O-heavy request handling
//
//  Alternative: multiple accept() threads (SO_REUSEPORT in Linux 3.9+)
//    - Multiple threads can bind the same port
//    - Kernel load-balances incoming connections across acceptors
//    - Better for ultra-high traffic (>100k connections/s)
//    - Phase 8 material
// ============================================================

// Global shutdown flag: set by signal handler
// Must be global + volatile (signal handlers can't use anything else safely)
// std::atomic is even better if we can use it from a signal handler
static std::atomic<bool> g_shutdown_requested{false};
static Server* g_server_instance = nullptr;

static void signal_handler(int signum) {
    // Signal handlers have severe restrictions:
    //   - Only async-signal-safe functions are allowed
    //   - Can't use printf, malloc, mutex, etc.
    //   - Can't throw exceptions
    //   - write() to fd is safe; std::cout is NOT
    //
    // Setting an atomic flag is safe. The accept loop checks it.
    g_shutdown_requested = true;
    if (g_server_instance) {
        g_server_instance->shutdown();
    }

    // Write directly to stderr (async-signal-safe)
    const char* msg = "\nShutdown signal received. Stopping server...\n";
    (void)::write(STDERR_FILENO, msg, strlen(msg));
}

Server::Server(const ServerConfig& config)
    : config_(config)
{
    // Register signal handlers for graceful shutdown
    // SIGINT:  Ctrl+C
    // SIGTERM: kill command, systemd stop
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);

    // Ignore SIGPIPE: sent when writing to a closed socket.
    // Without this, write() to a disconnected client kills our server.
    // We handle the EPIPE errno manually in send_response().
    std::signal(SIGPIPE, SIG_IGN);

    g_server_instance = this;

    // Create and configure the listening socket
    // This does socket() + setsockopt() + bind() + listen()
    listen_socket_ = Socket::create_server(config_);

    // Start the thread pool
    // Threads are created and start waiting for work immediately
    thread_pool_ = std::make_unique<ThreadPool>(config_.thread_count);

    LOG_INFO("Server initialized: "
             << config_.host << ":" << config_.port
             << " | threads=" << config_.thread_count
             << " | static=" << config_.static_dir);
}

void Server::run() {
    running_ = true;
    LOG_INFO("Server started. Listening on http://"
             << config_.host << ":" << config_.port << "/");
    LOG_INFO("Press Ctrl+C to stop.");

    accept_loop();

    LOG_INFO("Server shutting down gracefully...");
    // thread_pool_ destructor runs here: waits for all workers to finish
    // listen_socket_ destructor runs here: closes the listening fd
}

void Server::shutdown() {
    running_ = false;
}

void Server::accept_loop() {
    // ---- The Accept Loop ----
    // The simplest and most critical part of the server.
    // Every production HTTP server has exactly this structure.
    //
    // Potential improvements (Phase 8):
    //   - Use epoll to watch the listen socket for EPOLLIN
    //   - Accept multiple connections per wakeup (accept4() in a loop)
    //   - Use SO_REUSEPORT for multi-threaded accept

    while (running_ && !g_shutdown_requested) {
        sockaddr_in client_addr{};

        // accept() blocks until a client connects.
        // When Ctrl+C is pressed, the signal interrupts accept(),
        // returning -1 with errno=EINTR. Our Socket::accept()
        // returns an invalid socket in this case.
        Socket client = listen_socket_.accept(client_addr);

        if (!client.valid()) {
            // Could be EINTR (signal) or another error
            if (g_shutdown_requested || !running_) break;
            // Small sleep to avoid spinning on repeated errors
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        // Convert client IP to human-readable string for logging
        // inet_ntoa is not thread-safe (uses static buffer)
        // inet_ntop is thread-safe — always prefer it
        char ip_buf[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &client_addr.sin_addr, ip_buf, sizeof(ip_buf));
        std::string client_ip  = ip_buf;
        uint16_t    client_port = ntohs(client_addr.sin_port);
        std::string client_addr_str = client_ip + ":" + std::to_string(client_port);

        // ---- Hand off to thread pool ----
        // Move the socket into the lambda.
        // After this move, client is invalid — we no longer own the fd.
        // The lambda captures the socket by value (moved in),
        // so it owns the socket for the duration of the request.
        //
        // Lambda captures:
        //   sock       — by move (ownership transfer, unique resource)
        //   config_    — by const ref (shared read-only config is fine)
        //   addr_str   — by value (small string, copy is cheap and safe)
        // std::function requires copy-constructible lambdas, but Socket
        // is move-only. Wrap in shared_ptr so the lambda is copyable.
        auto sock_ptr = std::make_shared<Socket>(std::move(client));
        thread_pool_->enqueue(
            [sock_ptr,
             &cfg = config_,
             addr = std::move(client_addr_str)]() {

                // This runs on a worker thread
                ConnectionHandler handler(std::move(*sock_ptr), cfg, addr);
                handler.handle();
            }
        );
    }
}
