#pragma once

#include <string>
#include <filesystem>
#include <fstream>
#include <sys/sendfile.h>

#include "socket.hpp"
#include "request_parser.hpp"
#include "response.hpp"
#include "config.hpp"
#include "logger.hpp"

// ============================================================
//  ConnectionHandler — Manages the full lifecycle of one
//  HTTP connection (potentially many requests via keep-alive)
//
//  One ConnectionHandler instance per accepted connection.
//  Runs entirely on a single worker thread from the pool.
//
//  Lifecycle:
//    1. Worker thread calls handle()
//    2. Loop: read request → parse → route → respond
//    3. If keep-alive: loop back to step 2
//    4. If connection: close or timeout: exit
//    5. Socket RAII destructor closes the fd
//
//  Memory:
//    ConnectionHandler lives on the worker thread's stack
//    (allocated when we call handle() on the lambda in the pool).
//    The Socket member takes ownership of the fd via move.
//    No heap allocation for the handler itself.
//
//  I/O Model:
//    We use blocking I/O for simplicity in Phases 1-7.
//    Phase 8 will introduce epoll + non-blocking I/O.
//
//    Blocking read() on a socket:
//      - Thread blocks until data arrives OR connection closes
//      - If no data arrives, thread just sleeps (0 CPU usage)
//      - Fine for a thread pool — idle threads cost only stack memory
//
//    The problem with blocking I/O at scale:
//      - 10,000 concurrent connections needs 10,000 threads
//      - Each thread uses ~8MB stack → 80GB RAM
//      - Context-switching 10,000 threads kills performance
//      - Solution: epoll + async I/O (Phase 8)
// ============================================================

class ConnectionHandler {
public:
    ConnectionHandler(Socket&& socket,
                      const ServerConfig& config,
                      const std::string& client_ip);

    // Main entry point — called by worker thread.
    // Handles all requests on this connection until it closes.
    void handle();

private:
    // Read a complete HTTP request from the socket.
    // Returns false if connection was closed by client.
    bool read_request(std::string& buffer);

    // Route and handle one parsed request.
    // Returns false if connection should close.
    bool handle_request(const HttpRequest& req);

    // Serve a static file from the filesystem.
    HttpResponse serve_file(const HttpRequest& req);

    // Send response bytes over the socket.
    // Returns false if the send failed (connection broken).
    bool send_response(const HttpResponse& response);

    // Safely join a path under the static root.
    // Prevents directory traversal: /static/ + ../../etc/passwd
    // returns /static/ (or rejects the request).
    std::filesystem::path safe_join(const std::filesystem::path& root,
                                     const std::string& uri_path);

    Socket         socket_;
    const ServerConfig& config_;
    std::string    client_ip_;

    // Statistics for this connection
    uint64_t       requests_handled_ = 0;
};
