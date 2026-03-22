#pragma once

#include <curl/curl.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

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

 private:
  CURL* curl_ = nullptr;
};
