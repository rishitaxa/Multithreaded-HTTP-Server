# C++ Multithreaded HTTP Server

A production-style HTTP/1.1 server built from scratch in modern C++17, demonstrating deep systems programming knowledge including POSIX sockets, thread pool architecture, concurrent request handling, and RAII-based resource management.

Built as a portfolio project to demonstrate competency in systems programming concepts relevant to roles at Jane Street, HRT, and similar firms.

---

## Architecture

```
┌─────────────────────────────────────────────────────┐
│                    main()                           │
│   Parse config → Init logger → Create Server       │
└──────────────────────┬──────────────────────────────┘
                       │
┌──────────────────────▼──────────────────────────────┐
│                  Server (main thread)               │
│  socket() → bind() → listen() → accept loop        │
│                                                     │
│  For each connection:                               │
│    accept() → Socket(fd) → enqueue to ThreadPool   │
└──────────────────────┬──────────────────────────────┘
                       │
┌──────────────────────▼──────────────────────────────┐
│              ThreadPool (N worker threads)          │
│                                                     │
│  ┌──────────┐ ┌──────────┐ ┌──────────┐           │
│  │ Worker 0 │ │ Worker 1 │ │ Worker N │           │
│  │ (thread) │ │ (thread) │ │ (thread) │           │
│  └────┬─────┘ └────┬─────┘ └────┬─────┘           │
│       │            │            │                  │
│  ┌────▼────────────▼────────────▼──────────────┐  │
│  │         Task Queue (mutex-protected)         │  │
│  └─────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────┘
                       │
┌──────────────────────▼──────────────────────────────┐
│          ConnectionHandler (per connection)         │
│                                                     │
│  read_request() → RequestParser::parse()           │
│       → serve_file() → send_response()             │
│  [Keep-Alive loop: repeat for same connection]     │
└─────────────────────────────────────────────────────┘
```

---

## Features

### Core (Phases 1–7)
- **POSIX TCP sockets** — `socket()`, `bind()`, `listen()`, `accept()`, `recv()`, `send()`
- **HTTP/1.1 parsing** — request line, headers, body, keep-alive
- **Static file serving** — with correct MIME types for 20+ file formats
- **Thread pool** — fixed-size worker pool with condition variable task queue
- **Keep-alive connections** — HTTP/1.1 persistent connections
- **RAII resource management** — no manual `close()` calls, no fd leaks
- **Thread-safe logging** — timestamped, mutex-protected, file + stdout
- **Directory traversal prevention** — `safe_join()` with `weakly_canonical()`
- **Graceful shutdown** — `SIGINT`/`SIGTERM` handler, thread join
- **Configurable** — port, threads, static dir via CLI args

### Socket Options
- `SO_REUSEADDR` — fast server restarts during development
- `TCP_NODELAY` — disable Nagle's algorithm for lower latency
- `SO_KEEPALIVE` — detect dead connections at TCP level
- `SO_RCVTIMEO` — per-connection read timeout (Slowloris protection)

---

## Build & Run

### Requirements
- Linux (uses `epoll`, `sendfile`, `SO_REUSEPORT` in Phase 8)
- g++ with C++17 support (GCC 8+)
- POSIX-compliant OS

### Build
```bash
make           # Release build (optimized)
make debug     # Debug build with AddressSanitizer
```

### Run
```bash
make run                           # Default: port 8080, 4 threads
make run PORT=9090 THREADS=8      # Custom config
./bin/server --port=8080 --threads=4 --static=./static
```

### Test
```bash
# Basic request
curl -i http://localhost:8080/

# Check keep-alive
curl -i --keepalive-time 5 http://localhost:8080/ http://localhost:8080/

# Verify 404
curl -i http://localhost:8080/does-not-exist

# Verify security (should return 200 to root, not /etc/passwd)
curl -i "http://localhost:8080/../../../etc/passwd"
```

### Benchmark
```bash
make bench

# Or manually with wrk:
wrk -t4 -c100 -d10s http://localhost:8080/

# Or with Apache Bench:
ab -n 10000 -c 100 -k http://localhost:8080/
```

---

## Project Structure

```
http-server/
├── src/
│   ├── main.cpp              — Entry point, config parsing
│   ├── server.cpp            — Accept loop, signal handling
│   ├── socket.cpp            — POSIX socket RAII wrapper
│   ├── request_parser.cpp    — HTTP/1.1 incremental parser
│   ├── response.cpp          — Response builder + MIME types
│   ├── connection_handler.cpp — Per-connection request lifecycle
│   └── thread_pool.cpp       — Producer-consumer thread pool
├── include/
│   ├── config.hpp            — ServerConfig struct
│   ├── logger.hpp            — Thread-safe logger + macros
│   ├── socket.hpp            — Socket class declaration
│   ├── request_parser.hpp    — HttpRequest, RequestParser
│   ├── response.hpp          — HttpResponse builder
│   ├── connection_handler.hpp
│   ├── server.hpp
│   └── thread_pool.hpp
├── static/                   — Served files (auto-created)
├── logs/                     — Log output (auto-created)
├── Makefile
└── README.md
```

---

## Systems Concepts Demonstrated

### Networking
| Concept | Where |
|---------|-------|
| TCP 3-way handshake | `socket.cpp` — `listen()` / `accept()` |
| Network byte order | `htons()`, `htonl()` in `socket.cpp` |
| Socket options | `SO_REUSEADDR`, `TCP_NODELAY`, `SO_KEEPALIVE` |
| Partial reads/writes | `read_request()` loop, `send()` loop |
| HTTP/1.1 keep-alive | `ConnectionHandler::handle()` loop |

### Concurrency
| Concept | Where |
|---------|-------|
| Thread pool | `ThreadPool` class |
| Mutex + condition_variable | `thread_pool.cpp` task queue |
| Atomic flag | `std::atomic<bool> stop_`, `running_` |
| Producer-consumer pattern | `enqueue()` / `worker_loop()` |
| Deadlock avoidance | Lock released before task execution |
| Signal safety | `signal_handler()` uses only async-safe calls |

### Memory & Resources
| Concept | Where |
|---------|-------|
| RAII | `Socket` destructor → `close(fd)` |
| Move semantics | `Socket(Socket&&)`, lambda capture |
| No leaks | Every fd owned by a `Socket` RAII object |

---

## Phase Roadmap

- [x] **Phase 1** — TCP socket server, single client
- [x] **Phase 2** — HTTP/1.1 parsing, GET handling
- [x] **Phase 3** — Static file serving, MIME types
- [x] **Phase 4** — Multithreading (thread-per-connection)
- [x] **Phase 5** — Thread pool architecture
- [x] **Phase 6** — Keep-alive persistent connections
- [x] **Phase 7** — Logging, timeouts, error handling
- [ ] **Phase 8** — `epoll` non-blocking I/O, rate limiting, caching

---

## Performance Notes

**Bottlenecks at scale (and how Phase 8 addresses them):**

1. **Blocking I/O** — Each worker thread blocks on `recv()`. With 10k connections and 4 threads, 9,996 connections wait. `epoll` + non-blocking I/O lets one thread handle thousands of idle connections.

2. **Thread pool size** — Optimal thread count ≈ CPU cores (for CPU-bound work) or 2-4× cores (for I/O-bound work like file serving). Too many threads → context-switch overhead dominates.

3. **File reads** — `read()` into user space, then `write()` to socket = 2 copies through kernel. `sendfile()` syscall does kernel-space copy (zero-copy), 2× throughput for large files.

4. **`std::function` overhead** — ~50ns to construct. Acceptable for I/O-bound work; replace with templated queues for CPU-bound tasks.

---

## Author

Built incrementally as a systems programming study project. Each component was written with deep understanding of the underlying OS mechanisms, not cargo-culted from examples.
