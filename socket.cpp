#include "socket.hpp"

// ============================================================
//  Socket implementation
//
//  Every method here maps to one or more POSIX syscalls.
//  Understanding what the kernel does on each call is the
//  difference between a systems programmer and someone who
//  just copies Stack Overflow.
// ============================================================

Socket Socket::create_server(const ServerConfig& cfg) {
    // ---- Step 1: socket() ----
    // Creates a socket in the kernel and returns a file descriptor.
    //
    // Internally, the kernel:
    //   1. Allocates a 'struct socket' in kernel memory
    //   2. Allocates send/receive ring buffers (default ~87KB each on Linux)
    //   3. Initializes TCP state machine to CLOSED
    //   4. Adds an entry to the process's file descriptor table
    //   5. Returns the index (the fd number)
    //
    // AF_INET:     IPv4. Use AF_INET6 for IPv6 or dual-stack.
    // SOCK_STREAM: Reliable, ordered, connection-based. This is TCP.
    //              SOCK_DGRAM would be UDP — no connection, no ordering.
    // 0:           Protocol (0 = default for the socket type = TCP)
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);

    if (fd == INVALID_FD) {
        // errno is set by the kernel. Common values:
        //   EMFILE: process has too many open fds (hit ulimit)
        //   ENFILE: system-wide fd table is full
        //   ENOMEM: kernel out of memory
        throw std::runtime_error(
            std::string("socket() failed: ") + std::strerror(errno));
    }

    Socket sock(fd);

    // ---- Step 2: Configure socket options ----
    // These must be set BEFORE bind() for SO_REUSEADDR to take effect.
    sock.set_reuse_addr();
    sock.set_tcp_nodelay();
    sock.set_keep_alive();

    // ---- Step 3: bind() ----
    // Associates the socket with a specific local IP:port.
    //
    // The kernel maintains a table of (ip, port) → socket mappings.
    // bind() adds our entry to this table.
    //
    // If port < 1024 (privileged port), requires root or CAP_NET_BIND_SERVICE.
    // Our port 8080 is unprivileged — any user can bind it.
    //
    // sockaddr_in is the IPv4 address structure:
    //   sin_family: address family (AF_INET)
    //   sin_port:   port in network byte order (big-endian)
    //   sin_addr:   IP address in network byte order
    //
    // Why htons()? x86 CPUs are little-endian (LSB first).
    // Network protocol is big-endian (MSB first, "network byte order").
    // htons() = "host to network short" — converts 8080 to big-endian.
    // Without this, port 8080 (0x1F90) becomes 0x901F = 36895 on the wire.
    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(cfg.port);

    // INADDR_ANY = 0.0.0.0 = bind to ALL local interfaces.
    // htonl() = host to network long (32-bit).
    // Alternatively: inet_pton(AF_INET, cfg.host.c_str(), &addr.sin_addr)
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    // sockaddr_in must be cast to sockaddr* for the API.
    // This is a C-style polymorphism pattern from the 1980s.
    // The kernel uses the sin_family field to determine the actual type.
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        // Common errors:
        //   EADDRINUSE: another process owns this port
        //   EACCES:     trying to bind port < 1024 without root
        throw std::runtime_error(
            std::string("bind() failed on port ") +
            std::to_string(cfg.port) + ": " + std::strerror(errno));
    }

    // ---- Step 4: listen() ----
    // Marks the socket as passive — it will accept incoming connections
    // rather than initiate them.
    //
    // The kernel maintains TWO queues for each listening socket:
    //
    //   SYN queue (incomplete connections):
    //     - Connections that have sent SYN but not completed 3-way handshake
    //     - Kernel sends SYN-ACK and waits for client's ACK
    //     - Bounded by /proc/sys/net/ipv4/tcp_max_syn_backlog
    //
    //   Accept queue (completed connections):
    //     - Completed 3-way handshakes waiting for accept() to be called
    //     - Size = backlog parameter (we use 128)
    //     - If full, kernel drops incoming SYNs (client gets timeout)
    //
    // backlog=128 means up to 128 clients can complete their TCP handshake
    // before our accept() loop picks them up. During a burst, this prevents
    // connections from failing even if we're briefly slow to accept.
    if (::listen(fd, cfg.backlog) < 0) {
        throw std::runtime_error(
            std::string("listen() failed: ") + std::strerror(errno));
    }

    LOG_INFO("Server socket created on port " << cfg.port
             << " (fd=" << fd << ", backlog=" << cfg.backlog << ")");

    return sock;  // Move semantics: transfers ownership, no copy
}

void Socket::set_reuse_addr() {
    // setsockopt sets options on the socket.
    // SOL_SOCKET = option level (socket layer, not TCP/IP layer)
    // SO_REUSEADDR = the option
    // optval = pointer to the value (1 = enable)
    // optlen = size of optval
    int opt = 1;
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR,
                     &opt, sizeof(opt)) < 0) {
        // Non-fatal warning: server still works, just annoying to restart
        LOG_WARN("setsockopt(SO_REUSEADDR) failed: " << std::strerror(errno));
    }
}

void Socket::set_tcp_nodelay() {
    // IPPROTO_TCP = TCP protocol level (not socket level)
    // TCP_NODELAY = disable Nagle's algorithm
    //
    // Nagle's algorithm (1984): wait up to 200ms to batch small writes.
    // Good for terminal protocols (Telnet), bad for HTTP responses.
    // With HTTP, we send a complete response in one shot — no batching needed.
    // Disabling Nagle means our response is sent immediately.
    int opt = 1;
    if (::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY,
                     &opt, sizeof(opt)) < 0) {
        LOG_WARN("setsockopt(TCP_NODELAY) failed: " << std::strerror(errno));
    }
}

void Socket::set_keep_alive() {
    // TCP keep-alive: kernel sends empty probe packets on idle connections.
    // If the peer doesn't respond (crashed, network down), the connection
    // is declared dead and closed — freeing our server resources.
    //
    // Default intervals are very long (hours) on most Linux systems.
    // Configure via: /proc/sys/net/ipv4/tcp_keepalive_*
    // Or per-socket with TCP_KEEPIDLE, TCP_KEEPINTVL, TCP_KEEPCNT.
    // For now, we rely on our own application-level timeout (Phase 6).
    int opt = 1;
    if (::setsockopt(fd_, SOL_SOCKET, SO_KEEPALIVE,
                     &opt, sizeof(opt)) < 0) {
        LOG_WARN("setsockopt(SO_KEEPALIVE) failed: " << std::strerror(errno));
    }
}

void Socket::set_nonblocking() {
    // fcntl = file control. Works on any fd (files, sockets, pipes).
    //
    // F_GETFL: get current file status flags
    // F_SETFL: set file status flags
    // O_NONBLOCK: make I/O operations non-blocking
    //
    // We GET first, then OR in O_NONBLOCK, then SET.
    // This preserves other flags that may be set (e.g., O_ASYNC).
    // Simply setting O_NONBLOCK alone could clear important flags.
    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags < 0) {
        throw std::runtime_error(
            std::string("fcntl(F_GETFL) failed: ") + std::strerror(errno));
    }
    if (::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) < 0) {
        throw std::runtime_error(
            std::string("fcntl(F_SETFL, O_NONBLOCK) failed: ") + std::strerror(errno));
    }
}

Socket Socket::accept(sockaddr_in& client_addr) {
    // accept() dequeues the next completed connection from the accept queue.
    //
    // Internally:
    //   1. Blocks (in blocking mode) until accept queue is non-empty
    //   2. Removes the head of the accept queue
    //   3. Creates a NEW socket for this connection
    //   4. Returns a NEW fd for this connection socket
    //
    // The listening socket (fd_) remains open and unaffected.
    // The new socket has the full TCP connection state.
    //
    // client_addr is filled with the remote peer's IP:port.
    // socklen_t is used (not int) for POSIX compatibility.
    socklen_t len = sizeof(client_addr);
    int conn_fd   = ::accept(fd_,
                              reinterpret_cast<sockaddr*>(&client_addr),
                              &len);

    if (conn_fd < 0) {
        // In non-blocking mode: EAGAIN/EWOULDBLOCK means "no connections yet"
        // In blocking mode, this is a real error.
        // EINTR: interrupted by a signal (e.g., Ctrl+C). Retry or handle shutdown.
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            return Socket{};  // return invalid socket — caller checks valid()
        }
        throw std::runtime_error(
            std::string("accept() failed: ") + std::strerror(errno));
    }

    return Socket{conn_fd};
}
