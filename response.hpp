#pragma once

#include <string>
#include <unordered_map>
#include <sstream>
#include <filesystem>

// ============================================================
//  HttpResponse — Builder for HTTP/1.1 responses
//
//  HTTP/1.1 response format (RFC 7230):
//
//    HTTP-Version SP Status-Code SP Reason-Phrase CRLF
//    Header-Name: Header-Value CRLF
//    ...
//    CRLF
//    [body]
//
//  Example:
//    HTTP/1.1 200 OK\r\n
//    Content-Type: text/html; charset=utf-8\r\n
//    Content-Length: 1234\r\n
//    Connection: keep-alive\r\n
//    \r\n
//    <html>...</html>
//
//  Design Decision: Builder pattern.
//  ResponseBuilder::status(200).header(...).body(...).build()
//  reads like structured English and prevents partial construction.
//
//  MIME Type Handling:
//  MIME (Multipurpose Internet Mail Extensions) types tell the
//  browser HOW to interpret response bytes. Without Content-Type:
//  text/html, the browser might display HTML source as plain text.
// ============================================================

// ---- MIME Type Registry ----
class MimeTypes {
public:
    // Returns the MIME type for a file extension.
    // Falls back to "application/octet-stream" for unknown types,
    // which tells the browser to offer the file as a download.
    static std::string for_extension(const std::string& ext);
    static std::string for_path(const std::filesystem::path& p);
};

// ---- HTTP Status Codes ----
// Only the ones we'll generate (not an exhaustive list)
namespace HttpStatus {
    constexpr int OK                    = 200;
    constexpr int NOT_MODIFIED          = 304;
    constexpr int BAD_REQUEST           = 400;
    constexpr int FORBIDDEN             = 403;
    constexpr int NOT_FOUND             = 404;
    constexpr int METHOD_NOT_ALLOWED    = 405;
    constexpr int REQUEST_TOO_LARGE     = 413;
    constexpr int INTERNAL_SERVER_ERROR = 500;
    constexpr int NOT_IMPLEMENTED       = 501;
    constexpr int SERVICE_UNAVAILABLE   = 503;

    const char* reason(int code);
}

// ---- Response Builder ----
class HttpResponse {
public:
    HttpResponse() : status_code_(200) {}

    // Fluent builder interface — each method returns *this for chaining
    HttpResponse& status(int code) {
        status_code_ = code;
        return *this;
    }

    HttpResponse& header(const std::string& name, const std::string& value) {
        headers_[name] = value;
        return *this;
    }

    HttpResponse& body(const std::string& data, const std::string& content_type = "text/plain") {
        body_          = data;
        headers_["Content-Type"]   = content_type;
        headers_["Content-Length"] = std::to_string(data.size());
        return *this;
    }

    HttpResponse& keep_alive(bool alive, int timeout_secs = 30) {
        if (alive) {
            headers_["Connection"] = "keep-alive";
            headers_["Keep-Alive"] = "timeout=" + std::to_string(timeout_secs) + ", max=100";
        } else {
            headers_["Connection"] = "close";
        }
        return *this;
    }

    // Serialize to wire format (the actual bytes we send to the client)
    std::string serialize() const;

    // Factory methods for common responses
    static HttpResponse make_error(int code, const std::string& detail = "");
    static HttpResponse make_not_found(const std::string& path);

private:
    int status_code_;
    std::unordered_map<std::string, std::string> headers_;
    std::string body_;
};
