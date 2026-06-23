#pragma once

#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <stdexcept>
#include <string>

#include "config.hpp"
#include "logger.hpp"

// ============================================================
//  Socket — RAII wrapper around a POSIX socket file descriptor
//
//  RAII (Resource Acquisition Is Initialization) is THE most
//  important C++ idiom for systems programming. The rule:
//    - constructor acquires the resource
//    - destructor releases the resource
//    - no manual cleanup ever needed
//
//  Without RAII, every error path must remember to close(fd).
//  In a server with dozens of error paths, you WILL forget one,
//  causing file descriptor leaks (the kernel has a per-process
//  limit, typically 1024 or 65536).
//
//  This class is move-only (like std::unique_ptr). Copying a
//  socket fd would mean two objects trying to close the same fd.
// ============================================================

class Socket {
public:
    // Sentinel value — -1 means "no socket"
    static constexpr int INVALID_FD = -1;

    // ---- Constructors ----

    // Default: no socket (used as placeholder)
    Socket() : fd_(INVALID_FD) {}

    // Wrap an existing fd (e.g., returned by accept())
    explicit Socket(int fd) : fd_(fd) {}

    // Create a new TCP server socket
    // AF_INET  = IPv4 address family
    // SOCK_STREAM = TCP (reliable, ordered byte stream)
    // IPPROTO_TCP = explicitly specify TCP (0 would also work)
    static Socket create_server(const ServerConfig& cfg);

    // ---- Move semantics ----
    // Move constructor: transfer ownership, leave source empty
    Socket(Socket&& other) noexcept : fd_(other.fd_) {
        other.fd_ = INVALID_FD;  // source no longer owns the fd
    }

    Socket& operator=(Socket&& other) noexcept {
        if (this != &other) {
            close_fd();           // release our current resource first
            fd_       = other.fd_;
            other.fd_ = INVALID_FD;
        }
        return *this;
    }

    // Disable copy — two owners of same fd = double-close = UB
    Socket(const Socket&)            = delete;
    Socket& operator=(const Socket&) = delete;

    // Destructor: RAII cleanup — always runs, even on exception
    ~Socket() { close_fd(); }

    // ---- Accessors ----
    int  fd()    const { return fd_; }
    bool valid() const { return fd_ != INVALID_FD; }

    // Release ownership without closing (transfer to another system)
    int release() {
        int tmp = fd_;
        fd_     = INVALID_FD;
        return tmp;
    }

    // ---- Socket options ----

    // SO_REUSEADDR: allow rebinding port in TIME_WAIT state.
    // Critical for development — without it, every restart gives
    // "Address already in use" for ~60 seconds.
    void set_reuse_addr();

    // TCP_NODELAY: disable Nagle's algorithm.
    // Nagle buffers small writes and batches them to reduce
    // packet count. For HTTP, where we send complete responses,
    // Nagle adds latency. Disabling it sends data immediately.
    void set_tcp_nodelay();

    // SO_KEEPALIVE: kernel-level TCP keep-alive probes.
    // Different from HTTP keep-alive! This is at the TCP layer.
    // The kernel sends probe packets to detect dead connections
    // (e.g., client crashed, network cable pulled).
    void set_keep_alive();

    // Make the socket non-blocking.
    // In non-blocking mode, read()/write()/accept() return
    // immediately with EAGAIN/EWOULDBLOCK if no data is ready,
    // instead of blocking the thread indefinitely.
    // Required for epoll-based I/O (Phase 8).
    void set_nonblocking();

    // ---- I/O ----

    // Accept a new incoming connection.
    // Blocks until a client connects (blocking mode).
    // Returns a Socket wrapping the new connection fd.
    // client_addr is populated with the remote IP:port.
    Socket accept(sockaddr_in& client_addr);

private:
    void close_fd() {
        if (fd_ != INVALID_FD) {
            ::close(fd_);   // :: means global scope — POSIX close()
            fd_ = INVALID_FD;
        }
    }

    int fd_;
};
