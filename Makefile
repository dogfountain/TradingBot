# Convenience build when CMake is unavailable: `make`.
# The primary build system is CMake (see CMakeLists.txt). keep source lists
# compatible by globbing src/*.cpp and swapping tui.cpp <-> tui_stub.cpp here.
CXX ?= clang++
OPENSSL_PREFIX ?= $(shell brew --prefix openssl@3 2>/dev/null)
WARN_FLAGS := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wnon-virtual-dtor -Wold-style-cast
CXXFLAGS ?= -std=c++17 -O2 -DNDEBUG $(WARN_FLAGS) -I inc -I vendor/json/single_include
ifneq ($(OPENSSL_PREFIX),)
CXXFLAGS += -I$(OPENSSL_PREFIX)/include
LDFLAGS ?= -L$(OPENSSL_PREFIX)/lib $(shell curl-config --libs 2>/dev/null || echo -lcurl) -lcrypto
else
LDFLAGS ?= $(shell curl-config --libs 2>/dev/null || echo -lcurl) -lcrypto
endif

# Makefile build: no FTXUI. compile tui_stub instead of tui.cpp (CMake has full UI).
SRCS := $(filter-out src/tui.cpp,$(shell find src -type f -name '*.cpp'))

bot: $(SRCS)
	$(CXX) $(CXXFLAGS) -o $@ $(SRCS) $(LDFLAGS)

.PHONY: clean
clean:
	rm -f bot
