#pragma once

#include <string>
#include <cstdint>

// ============================================================
//  ServerConfig — Central configuration for the HTTP server
//
//  Design Decision: Using a plain struct (not a singleton or
//  global) keeps the config explicit and testable. Every
//  component that needs config receives it by const reference.
//  This makes dependencies visible and avoids hidden coupling.
// ============================================================

struct ServerConfig {
    // --- Network ---
    std::string host         = "0.0.0.0";  // bind to all interfaces
    uint16_t    port         = 8080;
    int         backlog      = 128;        // kernel listen queue depth

    // --- Thread Pool ---
    std::size_t thread_count = 4;          // worker threads

    // --- Timeouts (seconds) ---
    int         keep_alive_timeout = 30;   // idle connection timeout
    int         request_timeout    = 10;   // max time to read a full request

    // --- File Serving ---
    std::string static_dir   = "./static"; // root for static files
    std::string default_file = "index.html";

    // --- Logging ---
    std::string log_file     = "./logs/server.log";
    bool        log_to_stdout = true;

    // --- Limits ---
    std::size_t max_request_size  = 8192;   // 8 KB max request header
    std::size_t max_connections   = 1024;   // soft cap
};
