# =============================================================
#  Makefile — Build system for CppHttpServer
#
#  Usage:
#    make          — build (release mode)
#    make debug    — build with debug symbols and sanitizers
#    make clean    — remove build artifacts
#    make run      — build and run with defaults
#    make test     — run basic tests
#    make format   — clang-format all source files
#    make analyze  — run clang-tidy static analysis
#
#  Variables:
#    PORT=8080     — override port (make run PORT=9090)
#    THREADS=4     — override thread count
# =============================================================

# ---- Compiler settings ----
CXX      := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -Wshadow \
            -Wno-unused-parameter \
            -pthread          \
            -I include

# Release flags: optimize, strip debug info
RELEASE_FLAGS := -O2 -DNDEBUG

# Debug flags: no optimization, full debug info, sanitizers
DEBUG_FLAGS   := -g3 -O0 -fsanitize=address,undefined \
                 -fno-omit-frame-pointer -DDEBUG

# ---- Directories ----
SRC_DIR   := .
BUILD_DIR := build
BIN_DIR := bin

# ---- Source files ----
# Automatically find all .cpp files — add new files without modifying Makefile
SOURCES   := $(wildcard $(SRC_DIR)/*.cpp)
OBJECTS   := $(patsubst $(SRC_DIR)/%.cpp, $(BUILD_DIR)/%.o, $(SOURCES))

# ---- Target binary ----
TARGET    := $(BIN_DIR)/server
PORT      := 8080
THREADS   := 4

# ============================================================
#  Default target: release build
# ============================================================
.PHONY: all
all: CXXFLAGS += $(RELEASE_FLAGS)
all: dirs $(TARGET)
	@echo ""
	@echo "  Build complete: $(TARGET)"
	@echo "  Run with: make run"
	@echo ""

# ============================================================
#  Debug build: address sanitizer catches memory bugs
# ============================================================
.PHONY: debug
debug: CXXFLAGS += $(DEBUG_FLAGS)
debug: dirs $(TARGET)
	@echo ""
	@echo "  Debug build complete (AddressSanitizer enabled)"
	@echo ""

# ============================================================
#  Link: produce the final binary
# ============================================================
$(TARGET): $(OBJECTS)
	@mkdir -p $(BIN_DIR)
	$(CXX) $(CXXFLAGS) -o $@ $^
	@echo "  Linked: $@"

# ============================================================
#  Compile: each .cpp → .o
#  -MMD -MP: generate .d dependency files (track #includes)
#  This means changing a header automatically rebuilds dependents
# ============================================================
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@
	@echo "  Compiled: $<"

# Include auto-generated dependency files (silently if missing)
-include $(wildcard $(BUILD_DIR)/*.d)

# ============================================================
#  Utility targets
# ============================================================

.PHONY: dirs
dirs:
	@mkdir -p $(BUILD_DIR) $(BIN_DIR) static logs

.PHONY: run
run: all
	./$(TARGET) --port=$(PORT) --threads=$(THREADS)

.PHONY: clean
clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)
	@echo "  Cleaned build artifacts"

.PHONY: test
test: all
	@echo "--- Testing server startup ---"
	@./$(TARGET) --port=$(PORT) &
	@SERVER_PID=$$!; \
	sleep 1; \
	echo "--- GET / ---"; \
	curl -sv http://localhost:$(PORT)/ 2>&1 | head -30; \
	echo ""; \
	echo "--- GET /nonexistent ---"; \
	curl -sv http://localhost:$(PORT)/nonexistent 2>&1 | head -20; \
	echo ""; \
	echo "--- Keep-alive test ---"; \
	curl -sv --keepalive-time 5 \
		http://localhost:$(PORT)/ \
		http://localhost:$(PORT)/ \
		2>&1 | grep -E "(Connected|Re-using|HTTP/)"; \
	kill $$SERVER_PID 2>/dev/null; \
	echo "Test complete"

.PHONY: bench
bench: all
	@echo "--- Benchmarking with ab (Apache Bench) ---"
	@echo "Starting server..."
	@./$(TARGET) --port=$(PORT) --threads=$(THREADS) &
	@sleep 1
	@echo "Running: 10000 requests, 100 concurrent"
	@ab -n 10000 -c 100 -k http://localhost:$(PORT)/ 2>&1 | \
		grep -E "(Requests per second|Time per request|Transfer rate|Failed)"
	@pkill -f "$(TARGET)" 2>/dev/null; true

.PHONY: format
format:
	@which clang-format > /dev/null 2>&1 && \
		find src include -name "*.cpp" -o -name "*.hpp" | \
		xargs clang-format -i --style=Google || \
		echo "clang-format not installed"

.PHONY: analyze
analyze:
	@which clang-tidy > /dev/null 2>&1 && \
		clang-tidy $(SOURCES) -- $(CXXFLAGS) || \
		echo "clang-tidy not installed"

.PHONY: help
help:
	@echo "CppHttpServer Build System"
	@echo ""
	@echo "Targets:"
	@echo "  make         — release build"
	@echo "  make debug   — debug build with sanitizers"
	@echo "  make run     — build and run"
	@echo "  make test    — run integration tests"
	@echo "  make bench   — benchmark with Apache Bench"
	@echo "  make clean   — remove build artifacts"
	@echo ""
	@echo "Variables:"
	@echo "  PORT=N       — server port (default: 8080)"
	@echo "  THREADS=N    — worker threads (default: 4)"
