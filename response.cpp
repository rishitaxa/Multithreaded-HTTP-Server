#include "response.hpp"
#include <chrono>
#include <iomanip>
#include <ctime>
#include <sstream>

// ============================================================
//  MIME Type Registry
//
//  MIME types were invented for email attachments (RFC 2045, 1996)
//  and adopted by HTTP. The Content-Type header tells the receiving
//  end the format of the data so it can process it correctly.
//
//  Format: type/subtype[; parameters]
//  Examples:
//    text/html; charset=utf-8   → HTML document
//    image/png                  → PNG image
//    application/json           → JSON data
//    application/octet-stream   → unknown binary
// ============================================================

std::string MimeTypes::for_extension(const std::string& ext) {
    // Static map: initialized once, shared across all calls.
    // Thread-safe in C++11+ (static local init is guaranteed once).
    static const std::unordered_map<std::string, std::string> mime_map = {
        // Text types
        {".html",  "text/html; charset=utf-8"},
        {".htm",   "text/html; charset=utf-8"},
        {".css",   "text/css; charset=utf-8"},
        {".js",    "application/javascript; charset=utf-8"},
        {".json",  "application/json"},
        {".txt",   "text/plain; charset=utf-8"},
        {".xml",   "application/xml"},
        {".csv",   "text/csv"},
        {".md",    "text/markdown"},

        // Image types
        {".png",   "image/png"},
        {".jpg",   "image/jpeg"},
        {".jpeg",  "image/jpeg"},
        {".gif",   "image/gif"},
        {".svg",   "image/svg+xml"},
        {".ico",   "image/x-icon"},
        {".webp",  "image/webp"},

        // Font types
        {".woff",  "font/woff"},
        {".woff2", "font/woff2"},
        {".ttf",   "font/ttf"},

        // Application types
        {".pdf",   "application/pdf"},
        {".zip",   "application/zip"},
        {".gz",    "application/gzip"},

        // Audio/Video
        {".mp3",   "audio/mpeg"},
        {".mp4",   "video/mp4"},
        {".webm",  "video/webm"},
    };

    auto it = mime_map.find(ext);
    if (it != mime_map.end()) return it->second;

    // Default: tell the browser "I don't know what this is, download it"
    return "application/octet-stream";
}

std::string MimeTypes::for_path(const std::filesystem::path& p) {
    return for_extension(p.extension().string());
}

// ============================================================
//  HTTP Status Reason Phrases
//  RFC 7231 defines these; they're optional (clients use the code)
//  but help with debugging via curl/browser dev tools.
// ============================================================

const char* HttpStatus::reason(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 503: return "Service Unavailable";
        default:  return "Unknown";
    }
}

// ============================================================
//  Response serializer
//
//  The "wire format" is what actually goes over the TCP socket.
//  We must produce byte-perfect HTTP/1.1 responses or clients
//  will reject/misparse them.
// ============================================================

std::string HttpResponse::serialize() const {
    std::ostringstream oss;

    // ---- Status line ----
    // HTTP/1.1 SP code SP reason CRLF
    oss << "HTTP/1.1 "
        << status_code_ << " "
        << HttpStatus::reason(status_code_)
        << "\r\n";

    // ---- Required headers ----
    // Date: Required by HTTP/1.1 (RFC 7231 §7.1.1.2)
    // Format: "Tue, 15 Nov 1994 08:12:31 GMT" (RFC 7231 / IMF-fixdate)
    {
        auto now  = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        struct tm gmt_buf;
        gmtime_r(&time, &gmt_buf);  // gmtime_r is thread-safe; gmtime is NOT

        char date_buf[64];
        strftime(date_buf, sizeof(date_buf),
                 "%a, %d %b %Y %H:%M:%S GMT", &gmt_buf);
        oss << "Date: " << date_buf << "\r\n";
    }

    // Server identification (optional, some prefer to hide this in production)
    oss << "Server: CppHttpServer/1.0\r\n";

    // ---- User-supplied headers ----
    for (const auto& [name, value] : headers_) {
        oss << name << ": " << value << "\r\n";
    }

    // ---- Blank line separating headers from body ----
    // This \r\n\r\n is the exact marker the client's parser looks for
    oss << "\r\n";

    // ---- Body ----
    oss << body_;

    return oss.str();
}

HttpResponse HttpResponse::make_error(int code, const std::string& detail) {
    // Generate a simple HTML error page
    std::string reason = HttpStatus::reason(code);
    std::string html =
        "<!DOCTYPE html><html><head><title>" + std::to_string(code) + " " + reason +
        "</title></head><body><h1>" + std::to_string(code) + " " + reason + "</h1>";
    if (!detail.empty()) {
        html += "<p>" + detail + "</p>";
    }
    html += "<hr><p><em>CppHttpServer/1.0</em></p></body></html>";

    return HttpResponse{}
        .status(code)
        .body(html, "text/html; charset=utf-8");
}

HttpResponse HttpResponse::make_not_found(const std::string& path) {
    return make_error(HttpStatus::NOT_FOUND,
                      "The requested resource was not found: " + path);
}
