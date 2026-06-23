#pragma once

#include <string>
#include <unordered_map>
#include <optional>
#include <sstream>
#include <algorithm>
#include <cctype>

// ============================================================
//  HttpRequest — Parsed representation of an HTTP/1.1 request
//
//  HTTP/1.1 request format (RFC 7230):
//
//    METHOD SP Request-URI SP HTTP-Version CRLF
//    Header-Name: Header-Value CRLF
//    ...
//    CRLF
//    [optional body]
//
//  Example:
//    GET /index.html HTTP/1.1\r\n
//    Host: localhost:8080\r\n
//    Connection: keep-alive\r\n
//    \r\n
//
//  CRLF = \r\n (carriage return + line feed).
//  HTTP REQUIRES \r\n, not just \n. Many clients send only \n;
//  a robust parser handles both.
//
//  Design Decision: We use a value type (not pointer).
//  HttpRequest objects are small and short-lived — created per
//  request, processed, then destroyed. Value semantics are
//  simpler and cache-friendly.
// ============================================================

enum class HttpMethod {
    GET,
    POST,
    PUT,
    DELETE,
    HEAD,
    OPTIONS,
    UNKNOWN,
};

enum class ParseResult {
    OK,               // Fully parsed
    INCOMPLETE,       // Need more data (partial read)
    BAD_REQUEST,      // Malformed request
    REQUEST_TOO_LARGE,// Exceeds size limit
};

struct HttpRequest {
    HttpMethod   method  = HttpMethod::UNKNOWN;
    std::string  uri;            // e.g., "/index.html?foo=bar"
    std::string  path;           // URI without query string: "/index.html"
    std::string  query;          // query string: "foo=bar"
    std::string  version;        // "HTTP/1.1"
    std::string  body;

    // Headers stored in lowercase for case-insensitive lookup
    // HTTP spec: header names are case-insensitive (RFC 7230 §3.2)
    std::unordered_map<std::string, std::string> headers;

    // Convenience accessors
    std::string header(const std::string& name) const {
        auto it = headers.find(name);
        return it != headers.end() ? it->second : "";
    }

    bool keep_alive() const {
        // HTTP/1.1: keep-alive is DEFAULT. Must explicitly say "close".
        // HTTP/1.0: close is DEFAULT. Must explicitly say "keep-alive".
        auto conn = header("connection");
        std::transform(conn.begin(), conn.end(), conn.begin(), ::tolower);
        if (version == "HTTP/1.1") {
            return conn != "close";
        }
        return conn == "keep-alive";
    }

    std::string method_str() const {
        switch (method) {
            case HttpMethod::GET:     return "GET";
            case HttpMethod::POST:    return "POST";
            case HttpMethod::PUT:     return "PUT";
            case HttpMethod::DELETE:  return "DELETE";
            case HttpMethod::HEAD:    return "HEAD";
            case HttpMethod::OPTIONS: return "OPTIONS";
            default:                  return "UNKNOWN";
        }
    }
};

// ============================================================
//  RequestParser — Incremental HTTP/1.1 request parser
//
//  "Incremental" is key: TCP is a byte STREAM. A single
//  read() might give us:
//    - A partial request line (rare but possible on slow links)
//    - Multiple requests (pipelined, or keep-alive burst)
//    - Exactly one complete request
//
//  We accumulate bytes into a buffer and parse when we detect
//  the end-of-headers marker (\r\n\r\n or \n\n).
//
//  Design: Stateless parser (static methods). The caller owns
//  the buffer and state. This makes the parser pure and testable.
// ============================================================

class RequestParser {
public:
    // Feed raw bytes into the parser.
    // Returns ParseResult indicating if we have a complete request.
    static ParseResult parse(const std::string& raw,
                              HttpRequest& out,
                              std::size_t max_size = 8192);

private:
    static HttpMethod  parse_method(const std::string& s);
    static void        parse_uri(const std::string& uri, HttpRequest& req);
    static std::string to_lower(std::string s);
    static std::string trim(const std::string& s);
};
