cmake_minimum_required(VERSION 3.14)
project(PolymarketAIBot LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(ENABLE_TUI "Embedded FTXUI terminal dashboard (single binary)" ON)

if(ENABLE_TUI)
  include(FetchContent)
  FetchContent_Declare(
    ftxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI
    GIT_TAG v5.0.0)
  set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(ftxui)
endif()

find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

set(BOT_SOURCES
  src/main.cpp
  src/binance_spot.cpp
  src/ollama_launcher.cpp
  src/curl_http_client.cpp
  src/polymarket_builder_auth.cpp
  src/polymarket_client.cpp
  src/llm_client.cpp
  src/llm_memory.cpp
  src/probability_cache.cpp
  src/strategy.cpp
  src/risk_engine.cpp
  src/trade_executor.cpp
  src/logger.cpp
  src/outcome_tracker.cpp
)

if(ENABLE_TUI)
  list(APPEND BOT_SOURCES src/tui.cpp)
else()
  list(APPEND BOT_SOURCES src/tui_stub.cpp)
endif()

add_executable(bot ${BOT_SOURCES})

target_compile_options(bot PRIVATE
  $<$<CONFIG:Release>:-O3 -DNDEBUG -march=native>
  $<$<CONFIG:Debug>:-O0 -g>
)

target_link_libraries(bot PRIVATE CURL::libcurl OpenSSL::Crypto Threads::Threads)

if(ENABLE_TUI)
  target_compile_definitions(bot PRIVATE HAVE_FTXUI=1)
  target_link_libraries(bot PRIVATE ftxui::component ftxui::dom ftxui::screen)
endif()

target_include_directories(bot PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/inc
  ${CMAKE_CURRENT_SOURCE_DIR}/vendor/json/single_include
)
