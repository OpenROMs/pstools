#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "pstools/common.h"

namespace pstools {

struct SfoValue {
  bool is_string = false;
  std::string text;
  uint32_t number = 0;
};

class Sfo {
 public:
  static Sfo parse(const Bytes& data);
  std::optional<std::string> get_str(const std::string& key) const;
  std::optional<uint32_t> get_u32(const std::string& key) const;
  const std::map<std::string, SfoValue>& values() const { return values_; }

 private:
  std::map<std::string, SfoValue> values_;
};

struct SfoEntry {
  std::string key;
  bool is_string = false;
  std::string text;
  uint32_t number = 0;
  uint32_t slot = 0;
};

Bytes write_sfo(const std::vector<SfoEntry>& entries);

struct Sfb {
  static Sfb parse(const Bytes& data);
  std::optional<std::string> get(const std::string& key) const;
  const std::map<std::string, std::string>& values() const { return values_; }

 private:
  std::map<std::string, std::string> values_;
};

}  // namespace pstools
