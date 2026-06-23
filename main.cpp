#include <iostream>
#include <stdexcept>
#include <filesystem>

#include "server.hpp"
#include "config.hpp"
#include "logger.hpp"

// ============================================================
//  main() — Program entry point
//
//  Responsibilities:
//    1. Parse command-line arguments (or use defaults)
//    2. Initialize the logger
//    3. Create the static directory if missing
//    4. Construct and run the server
//    5. Handle top-level exceptions (last resort)
//
//  Design: main() is intentionally thin. All logic lives in
//  classes. This makes each component independently testable.
// ============================================================

// Parse a simple "key=value" argument
static void parse_arg(const std::string& arg, ServerConfig& cfg) {
    auto eq = arg.find('=');
    if (eq == std::string::npos) return;

    std::string key = arg.substr(0, eq);
    std::string val = arg.substr(eq + 1);

    if (key == "--port")    cfg.port         = static_cast<uint16_t>(std::stoi(val));
    if (key == "--threads") cfg.thread_count = static_cast<std::size_t>(std::stoi(val));
    if (key == "--static")  cfg.static_dir   = val;
    if (key == "--host")    cfg.host         = val;
}

int main(int argc, char* argv[]) {
    // ---- Configuration ----
    ServerConfig config;

    // Parse command-line arguments: ./server --port=8080 --threads=8
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [options]\n"
                      << "  --port=N       Port to listen on (default: 8080)\n"
                      << "  --threads=N    Worker threads (default: 4)\n"
                      << "  --static=PATH  Static files directory (default: ./static)\n"
                      << "  --host=ADDR    Host address (default: 0.0.0.0)\n";
            return 0;
        }
        parse_arg(arg, config);
    }

    // ---- Initialize Logger ----
    // Must be done before any LOG_* calls.
    // Creates log directory if needed.
    std::filesystem::create_directories(
        std::filesystem::path(config.log_file).parent_path());

    Logger::instance().init(config.log_file, config.log_to_stdout, LogLevel::DEBUG);

    LOG_INFO("=== C++ HTTP Server starting up ===");
    LOG_INFO("PID: " << ::getpid());

    // ---- Create static directory if missing ----
    if (!std::filesystem::exists(config.static_dir)) {
        std::filesystem::create_directories(config.static_dir);
        LOG_INFO("Created static directory: " << config.static_dir);
    }

    const std::filesystem::path index_path = std::filesystem::path(config.static_dir) / "index.html";
    if (!std::filesystem::exists(index_path)) {
        std::ofstream index(index_path);
        index << R"(<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>C++ HTTP Server</title>
    <style>
        body { font-family: monospace; max-width: 600px; margin: 100px auto; background: #0d1117; color: #c9d1d9; }
        h1   { color: #58a6ff; }
        code { background: #161b22; padding: 2px 6px; border-radius: 4px; color: #79c0ff; }
        pre  { background: #161b22; padding: 16px; border-radius: 6px; overflow-x: auto; }
    </style>
</head>
<body>
    <h1>&#128640; C++ HTTP Server</h1>
    <p>Your multithreaded HTTP server is running successfully.</p>
    <pre><code>Server: CppHttpServer/1.0
Protocol: HTTP/1.1
Concurrency: Thread Pool
Sockets: POSIX</code></pre>
    <p>Add files to <code>./static/</code> to serve them.</p>
</body>
</html>)";
        LOG_INFO("Created default index.html: " << index_path.string());
    }

    // ---- Run Server ----
    // All exceptions here are fatal — log and exit cleanly
    try {
        Server server(config);
        server.run();  // Blocks until shutdown signal
    }
    catch (const std::exception& e) {
        LOG_FATAL("Fatal error: " << e.what());
        return 1;
    }
    catch (...) {
        LOG_FATAL("Fatal unknown error");
        return 1;
    }

    LOG_INFO("=== Server stopped cleanly ===");
    return 0;
}
