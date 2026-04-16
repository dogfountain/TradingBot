cmake_minimum_required(VERSION 3.14)
project(PolymarketAIBot LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(ENABLE_TUI         "Embedded FTXUI terminal dashboard (single binary)" ON)
option(ENABLE_SANITIZERS  "Enable ASan+UBSan in Debug builds"                 OFF)
option(ENABLE_TESTS       "Build unit tests (requires network for GoogleTest FetchContent)" ON)
option(ENABLE_WERROR      "Treat warnings as errors"                          OFF)

include(FetchContent)

if(ENABLE_TUI)
  FetchContent_Declare(
    ftxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI
    # v5.1.0 added the `hyperlink` decorator (OSC-8) used to make every
    # market question clickable in the dashboard. v5.1.0 is otherwise a
    # source-compatible bump from v5.0.0 for the elements/components we use.
    GIT_TAG v5.1.0)
  set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(ftxui)
endif()

find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

# -------------------------------------------------------------------------
# Warning / sanitizer flags applied to all targets we build ourselves.
# -------------------------------------------------------------------------
set(BOT_WARN_FLAGS
  -Wall
  -Wextra
  -Wpedantic
  -Wshadow
  -Wconversion
  -Wnon-virtual-dtor
  -Wold-style-cast
)
if(ENABLE_WERROR)
  list(APPEND BOT_WARN_FLAGS -Werror)
endif()

set(BOT_SAN_FLAGS "")
if(ENABLE_SANITIZERS AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(BOT_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

# -------------------------------------------------------------------------
# Core sources are auto-derived so Makefile and CMake stay in sync.
# tui.cpp vs tui_stub.cpp is the only explicit swap.
# -------------------------------------------------------------------------
file(GLOB_RECURSE BOT_SOURCES_ALL CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(REMOVE_ITEM BOT_SOURCES_ALL
  "${CMAKE_CURRENT_SOURCE_DIR}/src/tui.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/tui_stub.cpp")

if(ENABLE_TUI)
  list(APPEND BOT_SOURCES_ALL "${CMAKE_CURRENT_SOURCE_DIR}/src/tui.cpp")
else()
  list(APPEND BOT_SOURCES_ALL "${CMAKE_CURRENT_SOURCE_DIR}/src/tui_stub.cpp")
endif()

# Shared library of non-main sources so the tests can link against them
# without rebuilding. `main.cpp` is excluded from the library.
set(BOT_CORE_SOURCES ${BOT_SOURCES_ALL})
list(REMOVE_ITEM BOT_CORE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")

add_library(bot_core STATIC ${BOT_CORE_SOURCES})
target_include_directories(bot_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/inc
  ${CMAKE_CURRENT_SOURCE_DIR}/vendor/json/single_include
)
target_compile_options(bot_core PRIVATE ${BOT_WARN_FLAGS})
target_compile_options(bot_core PUBLIC
  $<$<CONFIG:Release>:-O2 -DNDEBUG>
  $<$<CONFIG:Debug>:-O0 -g>
  ${BOT_SAN_FLAGS}
)
target_link_options(bot_core PUBLIC ${BOT_SAN_FLAGS})
target_link_libraries(bot_core PUBLIC CURL::libcurl OpenSSL::Crypto Threads::Threads)

if(ENABLE_TUI)
  target_compile_definitions(bot_core PUBLIC HAVE_FTXUI=1)
  target_link_libraries(bot_core PUBLIC ftxui::component ftxui::dom ftxui::screen)
endif()

add_executable(bot src/main.cpp)
target_compile_options(bot PRIVATE ${BOT_WARN_FLAGS})
target_link_libraries(bot PRIVATE bot_core)

# -------------------------------------------------------------------------
# Tests: GoogleTest via FetchContent, enabled by default.
# -------------------------------------------------------------------------
if(ENABLE_TESTS)
  enable_testing()
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest
    GIT_TAG        v1.14.0)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)

  file(GLOB TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp")

  if(TEST_SOURCES)
    add_executable(bot_tests ${TEST_SOURCES})
    target_compile_options(bot_tests PRIVATE ${BOT_WARN_FLAGS})
    target_link_libraries(bot_tests PRIVATE bot_core GTest::gtest GTest::gtest_main)
    target_include_directories(bot_tests PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/inc
      ${CMAKE_CURRENT_SOURCE_DIR}/vendor/json/single_include
    )
    include(GoogleTest)
    gtest_discover_tests(bot_tests)
  endif()
endif()
