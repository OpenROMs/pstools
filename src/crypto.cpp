#include "pstools/crypto.h"

#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

extern "C" {
#include "aes.h"
}

#include "pstools/common.h"

namespace pstools {

Aes128Cbc::Aes128Cbc(const Key128& key) : key_(key) {}

void Aes128Cbc::decrypt(const uint8_t* iv, uint8_t* data, size_t size) {
  if (size % 16 != 0) fail("AES-CBC length is not a multiple of 16");
  AES_ctx ctx{};
  AES_init_ctx_iv(&ctx, key_.data(), iv);
  AES_CBC_decrypt_buffer(&ctx, data, size);
}

void Aes128Cbc::encrypt(const uint8_t* iv, uint8_t* data, size_t size) {
  if (size % 16 != 0) fail("AES-CBC length is not a multiple of 16");
  AES_ctx ctx{};
  AES_init_ctx_iv(&ctx, key_.data(), iv);
  AES_CBC_encrypt_buffer(&ctx, data, size);
}

Key128 parse_key128(const std::string& text) {
  std::string clean;
  for (char c : text) {
    if (std::isxdigit(static_cast<unsigned char>(c))) clean.push_back(c);
  }
  if (clean.size() != 32) fail("an AES-128 key must be 32 hex digits");
  const Bytes raw = hex_decode(clean);
  Key128 key{};
  std::memcpy(key.data(), raw.data(), 16);
  return key;
}

static std::vector<Key128> keys_from_bytes(const Bytes& data) {
  std::vector<Key128> keys;
  if (data.size() == 16) {
    Key128 key{};
    std::memcpy(key.data(), data.data(), 16);
    keys.push_back(key);
    return keys;
  }
  std::string text(reinterpret_cast<const char*>(data.data()), data.size());
  std::string token;
  auto flush = [&]() {
    if (token.size() >= 32) {
      std::string clean;
      for (char c : token) {
        if (std::isxdigit(static_cast<unsigned char>(c))) clean.push_back(c);
      }
      if (clean.size() == 32) keys.push_back(parse_key128(clean));
    }
    token.clear();
  };
  for (char c : text) {
    if (std::isxdigit(static_cast<unsigned char>(c))) {
      token.push_back(c);
    } else {
      flush();
    }
  }
  flush();
  return keys;
}

std::vector<Key128> load_key_candidates(const std::string& value) {
  if (value.empty()) fail("a disc key is required; pass --key <hex|file>");
  std::error_code ec;
  if (std::filesystem::is_regular_file(value, ec)) {
    const Bytes data = read_file(value, 1 << 20);
    auto keys = keys_from_bytes(data);
    if (keys.empty()) fail("no 16-byte AES key found in " + value);
    return keys;
  }
  return {parse_key128(value)};
}

}  // namespace pstools
