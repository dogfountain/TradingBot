#include "curl_http_client.hpp"

#include <chrono>
#include <cstdlib>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

std::once_flag g_curl_init;

void init_curl_once() {
  std::call_once(g_curl_init, []() {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != 0) {
      throw std::runtime_error("curl_global_init failed");
    }
  });
}

struct WriteCtx {
  std::string* out;
  std::size_t max_bytes;
  bool truncated = false;
};

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* ctx = static_cast<WriteCtx*>(userdata);
  const size_t n = size * nmemb;
  if (ctx->out->size() + n > ctx->max_bytes) {
    ctx->truncated = true;
    // Signal an abort to libcurl by returning a short write count.
    return 0;
  }
  ctx->out->append(ptr, n);
  return n;
}

void apply_headers(CURL* curl, curl_slist*& list,
                   const std::vector<std::pair<std::string, std::string>>&
                       headers) {
  for (const auto& h : headers) {
    std::string line = h.first + ": " + h.second;
    list = curl_slist_append(list, line.c_str());
  }
  if (list) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
}

std::size_t env_size(const char* key, std::size_t dflt) {
  const char* v = std::getenv(key);
  if (!v || !v[0]) return dflt;
  try {
    return static_cast<std::size_t>(std::stoull(v));
  } catch (...) {
    return dflt;
  }
}

}  // namespace

CurlHttpClient::CurlHttpClient() {
  init_curl_once();
  curl_ = curl_easy_init();
  if (!curl_) throw std::runtime_error("curl_easy_init failed");
  max_body_bytes_ = env_size("CURL_HTTP_MAX_BODY_BYTES", max_body_bytes_);
  curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, write_cb);
  curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl_, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 60L);
  curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 15L);
  // Avoid libcurl installing SIGPIPE / SIGALRM handlers in a threaded context.
  curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
  // Cut dead-air hangs: <1KB/s for 30s kills the transfer.
  curl_easy_setopt(curl_, CURLOPT_LOW_SPEED_LIMIT, 1024L);
  curl_easy_setopt(curl_, CURLOPT_LOW_SPEED_TIME, 30L);
#if defined(CURLOPT_PROTOCOLS_STR)
  curl_easy_setopt(curl_, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl_, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
  curl_easy_setopt(curl_, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
  curl_easy_setopt(curl_, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
}

CurlHttpClient::~CurlHttpClient() {
  if (curl_) curl_easy_cleanup(curl_);
}

CurlHttpClient::CurlHttpClient(CurlHttpClient&& o) noexcept
    : curl_(o.curl_), max_body_bytes_(o.max_body_bytes_) {
  o.curl_ = nullptr;
}

CurlHttpClient& CurlHttpClient::operator=(CurlHttpClient&& o) noexcept {
  if (this != &o) {
    if (curl_) curl_easy_cleanup(curl_);
    curl_ = o.curl_;
    max_body_bytes_ = o.max_body_bytes_;
    o.curl_ = nullptr;
  }
  return *this;
}

std::string CurlHttpClient::get(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers) {
  std::string body;
  WriteCtx ctx{&body, max_body_bytes_, false};
  curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &ctx);
  curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl_, CURLOPT_HTTPGET, 1L);
  curl_easy_setopt(curl_, CURLOPT_POST, 0L);
  curl_slist* hdr_list = nullptr;
  apply_headers(curl_, hdr_list, headers);
  const CURLcode res = curl_easy_perform(curl_);
  if (hdr_list) curl_slist_free_all(hdr_list);
  if (ctx.truncated) {
    throw std::runtime_error("HTTP GET body exceeded cap (" +
                             std::to_string(max_body_bytes_) + " bytes)");
  }
  if (res != CURLE_OK) {
    throw std::runtime_error(std::string("curl GET failed: ") +
                             curl_easy_strerror(res));
  }
  long http_code = 0;
  curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &http_code);
  if (http_code < 200 || http_code >= 300) {
    throw std::runtime_error("HTTP GET status " + std::to_string(http_code) +
                             " body: " + body.substr(0, 500));
  }
  return body;
}

std::string CurlHttpClient::post(
    const std::string& url, const std::string& body,
    const std::vector<std::pair<std::string, std::string>>& headers) {
  std::string response;
  WriteCtx ctx{&response, max_body_bytes_, false};
  curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &ctx);
  curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl_, CURLOPT_POST, 1L);
  curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE_LARGE,
                   static_cast<curl_off_t>(body.size()));
  curl_slist* hdr_list = nullptr;
  apply_headers(curl_, hdr_list, headers);
  const CURLcode res = curl_easy_perform(curl_);
  if (hdr_list) curl_slist_free_all(hdr_list);
  if (ctx.truncated) {
    throw std::runtime_error("HTTP POST body exceeded cap (" +
                             std::to_string(max_body_bytes_) + " bytes)");
  }
  if (res != CURLE_OK) {
    throw std::runtime_error(std::string("curl POST failed: ") +
                             curl_easy_strerror(res));
  }
  long http_code = 0;
  curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &http_code);
  if (http_code < 200 || http_code >= 300) {
    throw std::runtime_error("HTTP POST status " + std::to_string(http_code) +
                             " body: " + response.substr(0, 500));
  }
  return response;
}

std::string http_get_with_retry(
    CurlHttpClient& http, const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    int max_attempts, int base_backoff_ms) {
  if (max_attempts < 1) max_attempts = 1;
  std::mt19937 rng{std::random_device{}()};

  std::exception_ptr last;
  for (int attempt = 0; attempt < max_attempts; ++attempt) {
    try {
      return http.get(url, headers);
    } catch (const std::exception&) {
      last = std::current_exception();
      if (attempt + 1 == max_attempts) break;
      const int ms = base_backoff_ms * (1 << attempt);
      std::uniform_int_distribution<int> jitter(0, ms / 2);
      std::this_thread::sleep_for(
          std::chrono::milliseconds(ms + jitter(rng)));
    }
  }
  std::rethrow_exception(last);
}
