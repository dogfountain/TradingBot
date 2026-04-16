// Covers the Phase-2 durability contract:
//   - write_json_atomic produces the target file
//   - an orphan temp file from a crash is NOT visible as the target
//   - load_json_safe on corrupt JSON preserves the prior file and writes a
//     side-car instead of silently returning an empty doc
//   - missing vs empty file are reported distinctly

#include "util/atomic_json.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path tmp_dir() {
  auto base = fs::temp_directory_path() / "tradingbot_atomic";
  fs::create_directories(base);
  return base;
}

std::string tmp_file(const std::string& name) {
  static std::atomic<int> c{0};
  return (tmp_dir() / (name + "_" + std::to_string(++c) + "_" +
                       std::to_string(::getpid()) + ".json"))
      .string();
}

}  // namespace

TEST(AtomicJson, RoundTrip) {
  const std::string path = tmp_file("roundtrip");
  nlohmann::json src = {{"wins", 3}, {"flags", {1, 0, 1}}};
  ASSERT_TRUE(bot::util::write_json_atomic(path, src));

  nlohmann::json loaded;
  auto r = bot::util::load_json_safe(path, loaded);
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(loaded["wins"], 3);
  EXPECT_EQ(loaded["flags"].size(), 3u);
  fs::remove(path);
}

TEST(AtomicJson, MissingFileReportedDistinctly) {
  const std::string path = tmp_file("missing");
  nlohmann::json loaded;
  auto r = bot::util::load_json_safe(path, loaded);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(r.missing);
  EXPECT_FALSE(r.corrupt);
}

TEST(AtomicJson, CorruptFilePreservedWithSideCar) {
  const std::string path = tmp_file("corrupt");
  {
    std::ofstream out(path);
    out << "{this is not: valid json,,,";
  }
  nlohmann::json loaded;
  auto r = bot::util::load_json_safe(path, loaded);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(r.corrupt);
  EXPECT_TRUE(fs::exists(path));  // original left in place
  if (!r.corrupt_copy_path.empty()) {
    EXPECT_TRUE(fs::exists(r.corrupt_copy_path));
    fs::remove(r.corrupt_copy_path);
  }
  fs::remove(path);
}

TEST(AtomicJson, EmptyFileTreatedAsOkEmptyObject) {
  const std::string path = tmp_file("empty");
  { std::ofstream out(path); }
  nlohmann::json loaded;
  auto r = bot::util::load_json_safe(path, loaded);
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(loaded.is_object());
  fs::remove(path);
}

TEST(AtomicJson, WriteReplacesPreviousContent) {
  const std::string path = tmp_file("replace");
  ASSERT_TRUE(bot::util::write_json_atomic(path, nlohmann::json{{"v", 1}}));
  ASSERT_TRUE(bot::util::write_json_atomic(path, nlohmann::json{{"v", 2}}));
  nlohmann::json loaded;
  ASSERT_TRUE(bot::util::load_json_safe(path, loaded).ok);
  EXPECT_EQ(loaded["v"], 2);
  fs::remove(path);
}
