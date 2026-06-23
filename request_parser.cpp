#include "request_parser.hpp"
#include <vector>

// ============================================================
//  RequestParser implementation
//
//  HTTP parsing sounds simple but has many edge cases:
//    - Header folding (obsolete but some clients still send it)
//    - Multiple values for the same header
//    - Chunked transfer encoding
//    - Unicode in URIs (percent-encoding)
//
//  We implement a pragmatic parser for HTTP/1.1 that handles
//  the 99% case correctly and rejects malformed input.
// ============================================================

ParseResult RequestParser::parse(const std::string& raw,
                                   HttpRequest& out,
                                   std::size_t max_size) {

    // ---- Size guard ----
    // Protect against large header attacks (SlowLoris etc.)
    if (raw.size() > max_size) {
        return ParseResult::REQUEST_TOO_LARGE;
    }

    // ---- Find end of headers ----
    // HTTP headers end with a blank line: \r\n\r\n (or \n\n)
    // If we can't find it, we have an incomplete request — need more data.
    //
    // We search for \r\n\r\n first (standard), then \n\n (lenient).
    std::size_t header_end = raw.find("\r\n\r\n");
    std::size_t body_start;
    std::string line_delim;

    if (header_end != std::string::npos) {
        body_start  = header_end + 4;  // skip past \r\n\r\n
        line_delim  = "\r\n";
    } else {
        header_end = raw.find("\n\n");
        if (header_end == std::string::npos) {
            return ParseResult::INCOMPLETE;  // need more bytes
        }
        body_start = header_end + 2;
        line_delim = "\n";
    }

    // ---- Split header section into lines ----
    std::string header_section = raw.substr(0, header_end);
    std::vector<std::string> lines;
    {
        std::size_t pos = 0;
        std::size_t found;
        while ((found = header_section.find(line_delim, pos)) != std::string::npos) {
            lines.push_back(header_section.substr(pos, found - pos));
            pos = found + line_delim.size();
        }
        // Remaining after last delimiter
        if (pos < header_section.size()) {
            lines.push_back(header_section.substr(pos));
        }
    }

    if (lines.empty()) {
        return ParseResult::BAD_REQUEST;
    }

    // ---- Parse Request Line ----
    // Format: METHOD SP URI SP HTTP-Version
    // Example: GET /index.html HTTP/1.1
    {
        std::istringstream iss(lines[0]);
        std::string method_str, uri_str, version_str;

        if (!(iss >> method_str >> uri_str >> version_str)) {
            return ParseResult::BAD_REQUEST;
        }

        out.method  = parse_method(method_str);
        out.version = version_str;

        if (out.method == HttpMethod::UNKNOWN) {
            return ParseResult::BAD_REQUEST;
        }

        // Version check: we support HTTP/1.0 and HTTP/1.1
        if (version_str != "HTTP/1.1" && version_str != "HTTP/1.0") {
            return ParseResult::BAD_REQUEST;
        }

        parse_uri(uri_str, out);
    }

    // ---- Parse Headers ----
    // Format: "Header-Name: Header-Value"
    // Names are case-insensitive — we normalize to lowercase.
    // Values are case-sensitive (except for specific ones like Connection).
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        if (line.empty()) continue;

        // Find the colon separator
        auto colon = line.find(':');
        if (colon == std::string::npos) {
            // Malformed header line — skip (lenient parsing)
            // A strict parser would return BAD_REQUEST here
            continue;
        }

        std::string name  = to_lower(trim(line.substr(0, colon)));
        std::string value = trim(line.substr(colon + 1));

        if (!name.empty()) {
            // If header already exists, append (e.g., multiple Cookie headers)
            auto it = out.headers.find(name);
            if (it != out.headers.end()) {
                it->second += ", " + value;
            } else {
                out.headers[name] = value;
            }
        }
    }

    // ---- Parse Body ----
    // Only relevant for POST/PUT with Content-Length.
    // For GET requests, there is typically no body.
    auto content_length_it = out.headers.find("content-length");
    if (content_length_it != out.headers.end()) {
        std::size_t content_length = 0;
        try {
            content_length = std::stoul(content_length_it->second);
        } catch (...) {
            return ParseResult::BAD_REQUEST;
        }

        // Check we have enough bytes in the raw buffer
        if (raw.size() < body_start + content_length) {
            return ParseResult::INCOMPLETE;  // body not fully received yet
        }

        out.body = raw.substr(body_start, content_length);
    }

    return ParseResult::OK;
}

HttpMethod RequestParser::parse_method(const std::string& s) {
    // Use a lookup map for clean extensibility
    // In a hot path, this could be replaced with a trie or perfect hash
    static const std::unordered_map<std::string, HttpMethod> methods = {
        {"GET",     HttpMethod::GET},
        {"POST",    HttpMethod::POST},
        {"PUT",     HttpMethod::PUT},
        {"DELETE",  HttpMethod::DELETE},
        {"HEAD",    HttpMethod::HEAD},
        {"OPTIONS", HttpMethod::OPTIONS},
    };
    auto it = methods.find(s);
    return it != methods.end() ? it->second : HttpMethod::UNKNOWN;
}

void RequestParser::parse_uri(const std::string& uri, HttpRequest& req) {
    req.uri = uri;

    // Split on '?' to separate path and query string
    auto qmark = uri.find('?');
    if (qmark != std::string::npos) {
        req.path  = uri.substr(0, qmark);
        req.query = uri.substr(qmark + 1);
    } else {
        req.path  = uri;
        req.query = "";
    }

    // Security: prevent directory traversal attacks.
    // A malicious client might send: GET /../../../etc/passwd HTTP/1.1
    // We reject any path that tries to escape the static root.
    // (A more robust approach: resolve the full path and verify it's
    //  under the static root using std::filesystem::canonical())
    if (req.path.find("..") != std::string::npos) {
        req.path = "/";  // redirect to root — or we could set an error flag
    }

    // Normalize: remove double slashes, etc. (simplified)
    // A production server would use a proper URI normalizer.
}

std::string RequestParser::to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string RequestParser::trim(const std::string& s) {
    // Remove leading and trailing whitespace
    auto start = s.find_first_not_of(" \t\r\n");
    auto end   = s.find_last_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    return s.substr(start, end - start + 1);
}
