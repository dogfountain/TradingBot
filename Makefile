# Convenience build when CMake is unavailable: `make`
# Requires OpenSSL (e.g. brew install openssl@3). Override with OPENSSL_PREFIX=/path/to/openssl
CXX ?= clang++
OPENSSL_PREFIX ?= $(shell brew --prefix openssl@3 2>/dev/null)
CXXFLAGS ?= -std=c++17 -O3 -DNDEBUG -march=native -I inc -I vendor/json/single_include
ifneq ($(OPENSSL_PREFIX),)
CXXFLAGS += -I$(OPENSSL_PREFIX)/include
LDFLAGS ?= -L$(OPENSSL_PREFIX)/lib $(shell curl-config --libs 2>/dev/null || echo -lcurl) -lcrypto
else
LDFLAGS ?= $(shell curl-config --libs 2>/dev/null || echo -lcurl) -lcrypto
endif
# Makefile build: no FTXUI; compile tui_stub instead of tui.cpp (CMake has full UI).
SRCS := $(filter-out src/tui.cpp,$(wildcard src/*.cpp))

bot: $(SRCS)
	$(CXX) $(CXXFLAGS) -o $@ $(SRCS) $(LDFLAGS)

.PHONY: clean
clean:
	rm -f bot
