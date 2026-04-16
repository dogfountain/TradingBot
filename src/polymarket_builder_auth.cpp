#include "polymarket_builder_auth.hpp"

#include <ctime>

#include <openssl/bio.h>
#include <openssl/buffer.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <cstring>
#include <stdexcept>

namespace {

std::vector<unsigned char> base64_decode_secret(const std::string& secret_b64) {
  std::string normalized = secret_b64;
  for (char& c : normalized) {
    if (c == '-') c = '+';
    if (c == '_') c = '/';
  }
  while (normalized.size() % 4) normalized.push_back('=');

  BIO* bio = BIO_new_mem_buf(normalized.data(),
                               static_cast<int>(normalized.size()));
  if (!bio) throw std::runtime_error("BIO_new_mem_buf failed");
  BIO* b64 = BIO_new(BIO_f_base64());
  if (!b64) {
    BIO_free(bio);
    throw std::runtime_error("BIO_f_base64 failed");
  }
  BIO_set_flags(b64, BIO_FLAGS_BASE64_NO_NL);
  bio = BIO_push(b64, bio);

  std::vector<unsigned char> out(normalized.size());
  int len = BIO_read(bio, out.data(), static_cast<int>(out.size()));
  BIO_free_all(bio);
  if (len <= 0) throw std::runtime_error("base64 decode failed for builder secret");
  out.resize(static_cast<size_t>(len));
  return out;
}

std::string hmac_sha256_b64_urlsafe(const std::vector<unsigned char>& key,
                                    const std::string& message) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int digest_len = 0;
  if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
            reinterpret_cast<const unsigned char*>(message.data()),
            message.size(), digest, &digest_len))
    throw std::runtime_error("HMAC-SHA256 failed");

  BIO* b64 = BIO_new(BIO_f_base64());
  BIO_set_flags(b64, BIO_FLAGS_BASE64_NO_NL);
  BUF_MEM* bptr = nullptr;
  BIO* bmem = BIO_new(BIO_s_mem());
  b64 = BIO_push(b64, bmem);
  BIO_write(b64, digest, static_cast<int>(digest_len));
  BIO_flush(b64);
  BIO_get_mem_ptr(b64, &bptr);
  std::string enc(bptr->data, bptr->length);
  BIO_free_all(b64);

  for (char& c : enc) {
    if (c == '+') c = '-';
    else if (c == '/') c = '_';
  }
  return enc;
}

}  // namespace

bool builder_creds_complete(const PolymarketBuilderCreds& c) {
  return !c.key.empty() && !c.secret.empty() && !c.passphrase.empty();
}

std::string request_path_from_url(const std::string& full_url) {
  const size_t scheme = full_url.find("://");
  if (scheme == std::string::npos) {
    if (!full_url.empty() && full_url[0] == '/') return full_url;
    return "/" + full_url;
  }
  const size_t path_start = full_url.find('/', scheme + 3);
  if (path_start == std::string::npos) return "/";
  return full_url.substr(path_start);
}

std::vector<std::pair<std::string, std::string>> polymarket_builder_headers(
    const PolymarketBuilderCreds& creds, const std::string& method,
    const std::string& request_path, const std::string& body) {
  const std::time_t ts = std::time(nullptr);
  const std::string ts_str = std::to_string(static_cast<long long>(ts));
  std::string message = ts_str + method + request_path;
  if (!body.empty()) message += body;

  const auto key_bytes = base64_decode_secret(creds.secret);
  const std::string sig = hmac_sha256_b64_urlsafe(key_bytes, message);

  return {{"POLY_BUILDER_API_KEY", creds.key},
          {"POLY_BUILDER_PASSPHRASE", creds.passphrase},
          {"POLY_BUILDER_SIGNATURE", sig},
          {"POLY_BUILDER_TIMESTAMP", ts_str}};
}
