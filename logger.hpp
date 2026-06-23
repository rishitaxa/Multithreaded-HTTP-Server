#pragma once

#include <string>
#include <fstream>
#include <mutex>
#include <sstream>
#include <iostream>
#include <chrono>
#include <iomanip>
#include <ctime>
#include <cstring>

// ============================================================
//  Logger — Thread-safe synchronous logger (Phase 7 will
//  upgrade this to async with a dedicated writer thread)
//
//  Design Decision: Macro-based log calls let us capture
//  __FILE__ and __LINE__ at the call site without the caller
//  passing them manually. The Logger class itself is a simple
//  singleton here because logging is genuinely global state.
//
//  Concurrency: A single mutex guards both stdout and file
//  writes. This is intentionally simple for Phase 1-6;
//  Phase 7 replaces the mutex with a lock-free queue.
// ============================================================

enum class LogLevel {
    DEBUG = 0,
    INFO  = 1,
    WARN  = 2,
    ERROR = 3,
    FATAL = 4,
};

class Logger {
public:
    // Returns the singleton instance
    static Logger& instance() {
        static Logger inst;
        return inst;
    }

    void init(const std::string& log_file, bool to_stdout, LogLevel min_level = LogLevel::DEBUG) {
        std::lock_guard<std::mutex> lock(mutex_);
        to_stdout_  = to_stdout;
        min_level_  = min_level;

        if (!log_file.empty()) {
            file_.open(log_file, std::ios::app);
            if (!file_.is_open()) {
                std::cerr << "[Logger] WARNING: Could not open log file: " << log_file << "\n";
            }
        }
    }

    void log(LogLevel level, const std::string& msg,
             const char* file = nullptr, int line = 0) {

        if (level < min_level_) return;

        // Format timestamp: 2024-01-15 14:30:05.123
        auto now   = std::chrono::system_clock::now();
        auto time  = std::chrono::system_clock::to_time_t(now);
        auto ms    = std::chrono::duration_cast<std::chrono::milliseconds>(
                         now.time_since_epoch()) % 1000;

        std::ostringstream oss;
        {
            // localtime_r is thread-safe; localtime is NOT (uses static buffer)
            struct tm tm_buf;
            localtime_r(&time, &tm_buf);
            oss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S")
                << '.' << std::setfill('0') << std::setw(3) << ms.count()
                << " [" << level_str(level) << "] ";
        }

        if (file && line) {
            // Strip path prefix — only show filename
            const char* base = strrchr(file, '/');
            oss << (base ? base + 1 : file) << ":" << line << " — ";
        }

        oss << msg << "\n";

        std::string formatted = oss.str();

        std::lock_guard<std::mutex> lock(mutex_);
        if (to_stdout_)  std::cout << formatted;
        if (file_.is_open()) file_ << formatted;
    }

    // Non-copyable, non-movable (singleton)
    Logger(const Logger&)            = delete;
    Logger& operator=(const Logger&) = delete;

private:
    Logger() = default;

    static const char* level_str(LogLevel l) {
        switch (l) {
            case LogLevel::DEBUG: return "DEBUG";
            case LogLevel::INFO:  return "INFO ";
            case LogLevel::WARN:  return "WARN ";
            case LogLevel::ERROR: return "ERROR";
            case LogLevel::FATAL: return "FATAL";
        }
        return "?????";
    }

    std::mutex    mutex_;
    std::ofstream file_;
    bool          to_stdout_ = true;
    LogLevel      min_level_ = LogLevel::DEBUG;
};

// ---- Convenience macros ----
// These capture file/line at the call site automatically.
// The do-while(0) idiom prevents issues in if-else chains.
#define LOG_DEBUG(msg) do { \
    std::ostringstream _oss; _oss << msg; \
    Logger::instance().log(LogLevel::DEBUG, _oss.str(), __FILE__, __LINE__); \
} while(0)

#define LOG_INFO(msg) do { \
    std::ostringstream _oss; _oss << msg; \
    Logger::instance().log(LogLevel::INFO, _oss.str(), __FILE__, __LINE__); \
} while(0)

#define LOG_WARN(msg) do { \
    std::ostringstream _oss; _oss << msg; \
    Logger::instance().log(LogLevel::WARN, _oss.str(), __FILE__, __LINE__); \
} while(0)

#define LOG_ERROR(msg) do { \
    std::ostringstream _oss; _oss << msg; \
    Logger::instance().log(LogLevel::ERROR, _oss.str(), __FILE__, __LINE__); \
} while(0)

#define LOG_FATAL(msg) do { \
    std::ostringstream _oss; _oss << msg; \
    Logger::instance().log(LogLevel::FATAL, _oss.str(), __FILE__, __LINE__); \
} while(0)
