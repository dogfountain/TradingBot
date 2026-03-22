#include "curl_http_client.hpp"

#include <mutex>
#include <stdexcept>

namespace {

std::once_flag g_curl_init;

void init_curl_once() {
  std::call_once(g_curl_init, []() {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != 0) {
      throw std::runtime_error("curl_global_init failed");
    }
  });
}

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* out = static_cast<std::string*>(userdata);
  out->append(ptr, size * nmemb);
  return size * nmemb;
}

void apply_headers(CURL* curl,
                   curl_slist*& list,
                   const std::vector<std::pair<std::string, std::string>>&
                       headers) {
  for (const auto& h : headers) {
    std::string line = h.first + ": " + h.second;
    list = curl_slist_append(list, line.c_str());
  }
  if (list) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
}

}  // namespace

CurlHttpClient::CurlHttpClient() {
  init_curl_once();
  curl_ = curl_easy_init();
  if (!curl_) throw std::runtime_error("curl_easy_init failed");
  curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, write_cb);
  curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 60L);
  curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 15L);
}

CurlHttpClient::~CurlHttpClient() {
  if (curl_) curl_easy_cleanup(curl_);
}

CurlHttpClient::CurlHttpClient(CurlHttpClient&& o) noexcept : curl_(o.curl_) {
  o.curl_ = nullptr;
}

CurlHttpClient& CurlHttpClient::operator=(CurlHttpClient&& o) noexcept {
  if (this != &o) {
    if (curl_) curl_easy_cleanup(curl_);
    curl_ = o.curl_;
    o.curl_ = nullptr;
  }
  return *this;
}

std::string CurlHttpClient::get(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers) {
  std::string body;
  curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl_, CURLOPT_HTTPGET, 1L);
  curl_easy_setopt(curl_, CURLOPT_POST, 0L);
  curl_slist* hdr_list = nullptr;
  apply_headers(curl_, hdr_list, headers);
  const CURLcode res = curl_easy_perform(curl_);
  if (hdr_list) curl_slist_free_all(hdr_list);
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
  curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &response);
  curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl_, CURLOPT_POST, 1L);
  curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE_LARGE,
                   static_cast<curl_off_t>(body.size()));
  curl_slist* hdr_list = nullptr;
  apply_headers(curl_, hdr_list, headers);
  const CURLcode res = curl_easy_perform(curl_);
  if (hdr_list) curl_slist_free_all(hdr_list);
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
