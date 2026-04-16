#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace bot::util {

// Atomically replace the JSON at `path` with `doc`:
//   1. write to `path.tmp.<pid>.<nonce>`
//   2. flush + fsync the temp file
//   3. rename(temp, path) so a crash at any point leaves either the
//      previous complete file or the new complete file — never a truncated
//      one. rename(2) is atomic on the same filesystem.
//
// Returns true on success. On failure, logs to std::cerr and leaves `path`
// untouched (the pre-existing file, if any, is preserved).
bool write_json_atomic(const std::string& path, const nlohmann::json& doc,
                       int indent = 2);

// Load `path` as JSON. If the file is missing, returns {ok=false, missing=true}.
// If the file exists but is corrupt (parse failure), the helper:
//   - moves it aside to "<path>.corrupt.<unix-ts>.json" (best-effort)
//   - returns {ok=false, corrupt=true}
// so callers can fall back to in-memory state without overwriting the good
// prior file. On success, `out` contains the parsed JSON.
struct LoadResult {
  bool ok = false;
  bool missing = false;
  bool corrupt = false;
  std::string corrupt_copy_path;  // populated when corrupt && copy succeeded
};
LoadResult load_json_safe(const std::string& path, nlohmann::json& out);

}  // namespace bot::util
