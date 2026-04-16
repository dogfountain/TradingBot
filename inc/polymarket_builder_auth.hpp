#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

struct PolymarketBuilderCreds {
  std::string key;
  std::string secret;
  std::string passphrase;
};

bool builder_creds_complete(const PolymarketBuilderCreds& c);

std::string request_path_from_url(const std::string& full_url);

std::vector<std::pair<std::string, std::string>> polymarket_builder_headers(
    const PolymarketBuilderCreds& creds, const std::string& method,
    const std::string& request_path, const std::string& body = "");
