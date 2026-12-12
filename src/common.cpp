#include "pstools/common.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace pstools {

uint64_t path_size(const fs::path& path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec) fail("cannot stat " + path.string() + ": " + ec.message());
  return size;
}

Bytes read_file(const fs::path& path, uint64_t max_bytes) {
  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot open " + path.string());
  in.seekg(0, std::ios::end);
  const std::streamoff end = in.tellg();
  if (end < 0) fail("cannot size " + path.string());
  if (static_cast<uint64_t>(end) > max_bytes) {
    fail(path.string() + " is larger than the " + std::to_string(max_bytes) + " byte cap");
  }
  in.seekg(0, std::ios::beg);
  Bytes data(static_cast<size_t>(end));
  if (!data.empty()) in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!in && !in.eof()) fail("cannot read " + path.string());
  return data;
}

void write_file(const fs::path& path, const Bytes& data) {
  ensure_parent(path);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) fail("cannot create " + path.string());
  if (!data.empty()) out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!out) fail("cannot write " + path.string());
}

void ensure_parent(const fs::path& path) {
  const auto parent = path.parent_path();
  if (parent.empty()) return;
  std::error_code ec;
  fs::create_directories(parent, ec);
  if (ec) fail("cannot create " + parent.string() + ": " + ec.message());
}

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t le64(const uint8_t* p) {
  return static_cast<uint64_t>(le32(p)) | (static_cast<uint64_t>(le32(p + 4)) << 32);
}
uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
uint64_t be64(const uint8_t* p) {
  return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4);
}
void put_le32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}
void put_be32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}
void put_le64(uint8_t* p, uint64_t v) {
  put_le32(p, static_cast<uint32_t>(v));
  put_le32(p + 4, static_cast<uint32_t>(v >> 32));
}
void put_be64(uint8_t* p, uint64_t v) {
  put_be32(p, static_cast<uint32_t>(v >> 32));
  put_be32(p + 4, static_cast<uint32_t>(v));
}

std::string cstr(const uint8_t* p, size_t max_len) {
  size_t len = 0;
  while (len < max_len && p[len] != 0) ++len;
  return std::string(reinterpret_cast<const char*>(p), len);
}

std::string hex_encode(const uint8_t* p, size_t len) {
  std::ostringstream out;
  out << std::hex << std::setfill('0');
  for (size_t i = 0; i < len; ++i) out << std::setw(2) << static_cast<unsigned>(p[i]);
  return out.str();
}

Bytes hex_decode(const std::string& text) {
  std::string clean;
  for (char c : text) {
    if (std::isxdigit(static_cast<unsigned char>(c))) clean.push_back(c);
  }
  if (clean.size() % 2 != 0) fail("hex string has an odd number of digits");
  Bytes out(clean.size() / 2);
  for (size_t i = 0; i < out.size(); ++i) {
    out[i] = static_cast<uint8_t>(std::stoul(clean.substr(i * 2, 2), nullptr, 16));
  }
  return out;
}

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

bool ends_with_ci(const std::string& text, const std::string& suffix) {
  if (suffix.size() > text.size()) return false;
  return lower(text.substr(text.size() - suffix.size())) == lower(suffix);
}

std::string basename_no_ext(const fs::path& path) {
  std::string name = path.filename().string();
  const auto dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0) name.resize(dot);
  return name;
}

void Progress::start(uint64_t total, const std::string& label) {
  total_ = total;
  last_percent_ = -1;
  label_ = label;
  if (!quiet_) {
    std::fprintf(stderr, "Progress: 0%% (%s)\n", label_.c_str());
    std::fflush(stderr);
    last_percent_ = 0;
  }
}

void Progress::update(uint64_t done) {
  if (quiet_ || total_ == 0) return;
  int percent = static_cast<int>((done * 100) / total_);
  if (percent > 100) percent = 100;
  if (percent == last_percent_) return;
  last_percent_ = percent;
  std::fprintf(stderr, "Progress: %d%%\n", percent);
  std::fflush(stderr);
}

void Progress::finish() {
  if (quiet_ || last_percent_ == 100) return;
  last_percent_ = 100;
  std::fprintf(stderr, "Progress: 100%%\n");
  std::fflush(stderr);
}

}  // namespace pstools
