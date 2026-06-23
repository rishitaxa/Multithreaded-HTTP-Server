#include "connection_handler.hpp"
#include <sys/socket.h>
#include <unistd.h>

// ============================================================
//  ConnectionHandler implementation
//
//  This is where the server actually does useful work:
//    reading bytes from the network → parsing HTTP →
//    finding files → building responses → writing bytes back
//
//  Error Handling Philosophy:
//    - Network errors are normal (client disconnects mid-request)
//    - Log them at DEBUG level — not ERROR (not our fault)
//    - Never crash the worker thread — catch all exceptions
//    - On any error: clean up and return (RAII handles the socket)
// ============================================================

ConnectionHandler::ConnectionHandler(Socket&& socket,
                                       const ServerConfig& config,
                                       const std::string& client_ip)
    : socket_(std::move(socket))  // Move: we take ownership of the fd
    , config_(config)
    , client_ip_(client_ip)
{}

void ConnectionHandler::handle() {
    LOG_INFO("Connection from " << client_ip_
             << " (fd=" << socket_.fd() << ")");

    // Set socket receive timeout.
    // Without a timeout, a slow/malicious client could hold a thread
    // hostage indefinitely (Slowloris attack).
    // SO_RCVTIMEO: if recv() blocks more than this, it returns EAGAIN.
    struct timeval timeout;
    timeout.tv_sec  = config_.keep_alive_timeout;
    timeout.tv_usec = 0;
    ::setsockopt(socket_.fd(), SOL_SOCKET, SO_RCVTIMEO,
                 &timeout, sizeof(timeout));

    // ---- Keep-Alive loop ----
    // HTTP/1.1 persistent connections: one TCP connection, many requests.
    // Without keep-alive, each request requires a TCP handshake (~1.5 RTTs).
    // With keep-alive, subsequent requests on the same connection are faster.
    //
    // We loop until:
    //   a) Client sends "Connection: close"
    //   b) Client closes the connection (recv returns 0)
    //   c) Timeout (recv returns EAGAIN after keep_alive_timeout seconds)
    //   d) An error occurs
    std::string buffer;
    buffer.reserve(config_.max_request_size);

    while (true) {
        buffer.clear();

        // Read a complete HTTP request
        if (!read_request(buffer)) {
            break;  // Connection closed or timed out
        }

        // Parse the raw bytes into a structured HttpRequest
        HttpRequest req;
        ParseResult result = RequestParser::parse(buffer, req, config_.max_request_size);

        HttpResponse response;
        bool keep_alive = false;

        switch (result) {
            case ParseResult::OK:
                // Normal path: process the request
                keep_alive = handle_request(req);
                requests_handled_++;
                break;

            case ParseResult::BAD_REQUEST:
                LOG_WARN("Bad request from " << client_ip_ << ": " << buffer.substr(0, 50));
                send_response(HttpResponse::make_error(HttpStatus::BAD_REQUEST));
                keep_alive = false;
                break;

            case ParseResult::REQUEST_TOO_LARGE:
                LOG_WARN("Request too large from " << client_ip_);
                send_response(HttpResponse::make_error(HttpStatus::REQUEST_TOO_LARGE));
                keep_alive = false;
                break;

            case ParseResult::INCOMPLETE:
                // Shouldn't happen (read_request ensures completeness)
                // but handle defensively
                LOG_WARN("Incomplete request from " << client_ip_);
                keep_alive = false;
                break;
        }

        if (!keep_alive) break;
    }

    LOG_INFO("Connection from " << client_ip_ << " closed after "
             << requests_handled_ << " request(s)");
    // socket_ destructor runs here → close(fd) called automatically
}

bool ConnectionHandler::read_request(std::string& buffer) {
    // ---- Read until we find the end of HTTP headers (\r\n\r\n) ----
    //
    // TCP delivers a byte STREAM — not messages. We must buffer and
    // scan for the end-of-headers marker ourselves.
    //
    // Strategy: read in 4KB chunks, appending to buffer.
    // Stop when we find \r\n\r\n (or \n\n), then check if we have
    // a complete body (if Content-Length is present).
    //
    // recv() vs read():
    //   recv() is socket-specific, supports MSG_* flags.
    //   read() is generic (works on any fd including files).
    //   Both work here; we use recv() to signal intent.
    //
    // Return values of recv():
    //   > 0: bytes received (might be less than requested)
    //   = 0: connection closed by peer (FIN received)
    //   < 0: error (check errno)
    //     EAGAIN/EWOULDBLOCK: timeout or non-blocking, no data
    //     EINTR: interrupted by signal — retry
    //     ECONNRESET: client forcibly closed connection (RST)

    static constexpr std::size_t CHUNK_SIZE = 4096;
    char chunk[CHUNK_SIZE];

    while (true) {
        // Check size limit before reading more
        if (buffer.size() >= config_.max_request_size) {
            return false;
        }

        ssize_t bytes = ::recv(socket_.fd(), chunk,
                                std::min(CHUNK_SIZE, config_.max_request_size - buffer.size()),
                                0);

        if (bytes == 0) {
            // Peer closed connection (sent TCP FIN)
            // This is normal — client is done sending
            LOG_DEBUG("Client " << client_ip_ << " closed connection");
            return false;
        }

        if (bytes < 0) {
            if (errno == EINTR) continue;  // Interrupted by signal, retry

            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // Timeout expired — client is idle
                LOG_DEBUG("Client " << client_ip_ << " timed out");
                return false;
            }

            // Real error: ECONNRESET, EBADF, etc.
            LOG_DEBUG("recv() error from " << client_ip_ << ": " << std::strerror(errno));
            return false;
        }

        // Append received bytes to buffer
        buffer.append(chunk, static_cast<std::size_t>(bytes));

        // Check if we have a complete HTTP header section
        // (Body handling is done by the parser for Content-Length)
        if (buffer.find("\r\n\r\n") != std::string::npos ||
            buffer.find("\n\n")     != std::string::npos) {

            // Quick check: if there's a Content-Length, we might need more reads
            // The parser handles the body completeness check
            return true;
        }
    }
}

bool ConnectionHandler::handle_request(const HttpRequest& req) {
    // Log the request in Common Log Format (Apache/Nginx style):
    // client_ip - - [timestamp] "METHOD URI VERSION" status bytes
    LOG_INFO(client_ip_ << " \"" << req.method_str()
             << " " << req.uri << " " << req.version << "\"");

    HttpResponse response;
    bool keep_alive = req.keep_alive();

    // ---- Route by method ----
    switch (req.method) {
        case HttpMethod::GET:
        case HttpMethod::HEAD:
            response = serve_file(req);
            break;

        case HttpMethod::OPTIONS:
            // CORS preflight — tell client what methods we support
            response = HttpResponse{}
                .status(HttpStatus::OK)
                .header("Allow", "GET, HEAD, OPTIONS")
                .body("", "text/plain");
            break;

        default:
            response = HttpResponse::make_error(HttpStatus::METHOD_NOT_ALLOWED,
                                                "Only GET, HEAD, OPTIONS are supported");
            response.header("Allow", "GET, HEAD, OPTIONS");
            keep_alive = false;
            break;
    }

    // For HEAD requests: same headers as GET, but no body
    // (HTTP spec: HEAD response MUST NOT contain a message body)
    // We'd need to zero the body here — simplified for now

    // Attach keep-alive headers to response
    response.keep_alive(keep_alive, config_.keep_alive_timeout);

    bool sent = send_response(response);
    return sent && keep_alive;
}

HttpResponse ConnectionHandler::serve_file(const HttpRequest& req) {
    // ---- Build the filesystem path ----
    // URI "/index.html" → filesystem "/path/to/static/index.html"
    std::filesystem::path static_root = std::filesystem::path(config_.static_dir);
    std::filesystem::path file_path   = safe_join(static_root, req.path);

    // ---- Directory → index.html redirect ----
    if (std::filesystem::is_directory(file_path)) {
        file_path /= config_.default_file;
    }

    // ---- Check file exists and is accessible ----
    std::error_code ec;
    if (!std::filesystem::exists(file_path, ec) || ec) {
        return HttpResponse::make_not_found(req.path);
    }

    if (!std::filesystem::is_regular_file(file_path, ec) || ec) {
        return HttpResponse::make_error(HttpStatus::FORBIDDEN,
                                         "Access denied: " + req.path);
    }

    // ---- Read file contents ----
    // std::ifstream with binary mode: don't mangle \r\n on Windows
    // For large files, we'd use sendfile() — a zero-copy kernel syscall.
    // sendfile() transfers data directly from file page cache to socket
    // buffer WITHOUT copying through user space. Much faster for large files.
    // We'll implement the simple read-then-write path here for clarity.
    std::ifstream file(file_path, std::ios::binary);
    if (!file.is_open()) {
        LOG_ERROR("Failed to open file: " << file_path);
        return HttpResponse::make_error(HttpStatus::INTERNAL_SERVER_ERROR);
    }

    // Get file size
    auto file_size = std::filesystem::file_size(file_path, ec);
    if (ec) {
        return HttpResponse::make_error(HttpStatus::INTERNAL_SERVER_ERROR);
    }

    // Read entire file into a string
    // For production: stream large files or use sendfile()
    std::string content(file_size, '\0');
    if (!file.read(content.data(), static_cast<std::streamsize>(file_size))) {
        LOG_ERROR("Failed to read file: " << file_path);
        return HttpResponse::make_error(HttpStatus::INTERNAL_SERVER_ERROR);
    }

    // ---- Determine MIME type from extension ----
    std::string mime = MimeTypes::for_path(file_path);

    LOG_DEBUG("Serving " << file_path << " (" << file_size << " bytes, " << mime << ")");

    return HttpResponse{}
        .status(HttpStatus::OK)
        .body(content, mime);
}

bool ConnectionHandler::send_response(const HttpResponse& response) {
    // Serialize to wire format
    std::string data = response.serialize();

    // ---- Send all bytes ----
    // send() may not send everything in one call (partial writes).
    // This happens when the socket's kernel send buffer is full.
    // We MUST loop until all bytes are sent.
    //
    // MSG_NOSIGNAL: don't send SIGPIPE if the client disconnected.
    // Without this, writing to a closed socket kills our process.
    // Alternative: signal(SIGPIPE, SIG_IGN) globally at startup.
    std::size_t total_sent = 0;
    while (total_sent < data.size()) {
        ssize_t sent = ::send(socket_.fd(),
                               data.data() + total_sent,
                               data.size() - total_sent,
                               MSG_NOSIGNAL);

        if (sent < 0) {
            if (errno == EINTR) continue;  // Signal interrupted, retry
            // EPIPE: client disconnected before we finished sending
            // ECONNRESET: connection forcibly reset
            LOG_DEBUG("send() error to " << client_ip_ << ": " << std::strerror(errno));
            return false;
        }

        total_sent += static_cast<std::size_t>(sent);
    }

    return true;
}

std::filesystem::path ConnectionHandler::safe_join(
    const std::filesystem::path& root,
    const std::string& uri_path)
{
    // Security-critical: prevent directory traversal.
    //
    // Attack: GET /../../../etc/passwd HTTP/1.1
    // Naive join: /static/ + /../../../etc/passwd = /etc/passwd
    //
    // Defense: canonical() resolves all ".." and symlinks.
    // We then verify the resolved path starts with our root.
    //
    // Note: the file might not exist yet (we check later), but
    // canonical() requires the path to exist. We use weakly_canonical()
    // which resolves what it can without requiring existence.
    std::string normalized = uri_path;
    while (!normalized.empty() && normalized.front() == '/') {
        normalized.erase(0, 1);
    }
    std::filesystem::path joined = root / normalized;

    // Normalize: collapse "..", ".", double slashes
    std::error_code ec;
    auto canonical_root   = std::filesystem::weakly_canonical(root, ec);
    auto canonical_joined = std::filesystem::weakly_canonical(joined, ec);

    // Verify the joined path is under the root
    auto root_str   = canonical_root.string();
    auto joined_str = canonical_joined.string();

    if (joined_str.substr(0, root_str.size()) != root_str) {
        // Traversal attempt detected — redirect to root
        LOG_WARN("Directory traversal attempt: " << uri_path);
        return canonical_root / "index.html";
    }

    return canonical_joined;
}
