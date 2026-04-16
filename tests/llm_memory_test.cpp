// Critical invariant: a corrupt memory file must NEVER be overwritten.
// Previously append_buy_memory_entry started from [] on parse failure and
// wrote that over the live file. this test guards against the regression.

#include "llm_memory.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

fs::path tmp_dir() {
  auto base = fs::temp_directory_path() / "tradingbot_memtest";
  fs::create_directories(base);
  return base;
}

std::string tmp_path(const std::string& name) {
  static std::atomic<int> c{0};
  return (tmp_dir() / (name + "_" + std::to_string(++c) + "_" +
                       std::to_string(::getpid()) + ".json"))
      .string();
}

std::string read_file(const std::string& path) {
  std::ifstream f(path);
  return std::string((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
}

}  // namespace

TEST(LlmMemory, AppendWritesThroughAtomic) {
  const std::string path = tmp_path("append");
  append_buy_memory_entry(path, "q?", "I think YES.", true);
  ASSERT_TRUE(fs::exists(path));
  const std::string text = read_file(path);
  EXPECT_NE(text.find("\"yes_won\": true"), std::string::npos);
  EXPECT_NE(text.find("I think YES."), std::string::npos);
  fs::remove(path);
}

TEST(LlmMemory, AppendRefusesOnCorruptFile) {
  const std::string path = tmp_path("corrupt_no_wipe");
  {
    std::ofstream out(path);
    out << "{corrupt" << std::endl;
  }
  const std::string before = read_file(path);

  append_buy_memory_entry(path, "q?", "reasoning", true);

  // File still exists but was NOT overwritten (guarded by the no-wipe rule).
  ASSERT_TRUE(fs::exists(path));
  const std::string after = read_file(path);
  EXPECT_EQ(before, after);

  // Remove the side-car created by load_json_safe, if any.
  for (const auto& entry : fs::directory_iterator(tmp_dir())) {
    const auto name = entry.path().filename().string();
    if (name.find(".corrupt.") != std::string::npos) fs::remove(entry.path());
  }
  fs::remove(path);
}

TEST(LlmMemory, LoadReturnsEmptyWhenMissing) {
  const std::string path = tmp_path("missing_load");
  EXPECT_TRUE(load_buy_memory_for_prompt(path).empty());
}

TEST(LlmMemory, PathDerivationFromCsv) {
  EXPECT_EQ(llm_memory_path_from_csv("/tmp/foo.csv"),
            "/tmp/foo.llm_memory.json");
  EXPECT_EQ(llm_memory_path_from_csv("bar"),
            "bar.llm_memory.json");
}
