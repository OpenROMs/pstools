#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pstools {

using Key128 = std::array<uint8_t, 16>;

class Aes128Cbc {
 public:
  explicit Aes128Cbc(const Key128& key);
  void decrypt(const uint8_t* iv, uint8_t* data, size_t size);
  void encrypt(const uint8_t* iv, uint8_t* data, size_t size);

 private:
  Key128 key_;
};

Key128 parse_key128(const std::string& text);
std::vector<Key128> load_key_candidates(const std::string& value);

}  // namespace pstools
