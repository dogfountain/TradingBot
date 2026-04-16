#pragma once

#include <curl/curl.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

// Thread-safety: a single CurlHttpClient holds one `CURL*` easy handle and
// is NOT safe to share across threads. Create one per thread (or use a
// pool) if concurrent requests are needed. Global curl_global_init is
// performed once via std::call_once in the .cpp.
class CurlHttpClient {
 public:
  CurlHttpClient();
  ~CurlHttpClient();

  CurlHttpClient(const CurlHttpClient&) = delete;
  CurlHttpClient& operator=(const CurlHttpClient&) = delete;
  CurlHttpClient(CurlHttpClient&&) noexcept;
  CurlHttpClient& operator=(CurlHttpClient&&) noexcept;

  std::string get(const std::string& url,
                  const std::vector<std::pair<std::string, std::string>>&
                      headers = {});
  std::string post(const std::string& url, const std::string& body,
                   const std::vector<std::pair<std::string, std::string>>&
                       headers);

  // Cap on response body size (bytes). Requests that exceed it abort with
  // std::runtime_error("body too large"). Default is 16 MiB and can be
  // overridden via CURL_HTTP_MAX_BODY_BYTES (env, parsed at construction).
  std::size_t max_body_bytes() const { return max_body_bytes_; }

 private:
  CURL* curl_ = nullptr;
  std::size_t max_body_bytes_ = 16ull * 1024ull * 1024ull;
};

// Retry a synchronous GET with exponential backoff. Only retries transient
// failures (connection errors, 5xx, 429 honoring Retry-After up to a cap).
// Returns the response body or rethrows the last exception.
std::string http_get_with_retry(
    CurlHttpClient& http, const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers = {},
    int max_attempts = 3, int base_backoff_ms = 250);
