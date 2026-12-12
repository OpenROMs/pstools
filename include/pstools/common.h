#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace pstools {

using Bytes = std::vector<uint8_t>;
namespace fs = std::filesystem;

class Error : public std::runtime_error {
 public:
  explicit Error(const std::string& message) : std::runtime_error(message) {}
};

[[noreturn]] inline void fail(const std::string& message) { throw Error(message); }

uint64_t path_size(const fs::path& path);
Bytes read_file(const fs::path& path, uint64_t max_bytes = UINT64_MAX);
void write_file(const fs::path& path, const Bytes& data);
void ensure_parent(const fs::path& path);

uint16_t le16(const uint8_t* p);
uint32_t le32(const uint8_t* p);
uint64_t le64(const uint8_t* p);
uint16_t be16(const uint8_t* p);
uint32_t be32(const uint8_t* p);
uint64_t be64(const uint8_t* p);
void put_le32(uint8_t* p, uint32_t v);
void put_be32(uint8_t* p, uint32_t v);
void put_le64(uint8_t* p, uint64_t v);
void put_be64(uint8_t* p, uint64_t v);

std::string cstr(const uint8_t* p, size_t max_len);
std::string hex_encode(const uint8_t* p, size_t len);
Bytes hex_decode(const std::string& text);
std::string lower(std::string text);
bool ends_with_ci(const std::string& text, const std::string& suffix);
std::string basename_no_ext(const fs::path& path);

class Progress {
 public:
  Progress(bool quiet = false) : quiet_(quiet) {}
  void start(uint64_t total, const std::string& label);
  void update(uint64_t done);
  void finish();
  void set_quiet(bool quiet) { quiet_ = quiet; }

 private:
  bool quiet_ = false;
  uint64_t total_ = 0;
  int last_percent_ = -1;
  std::string label_;
};

}  // namespace pstools
