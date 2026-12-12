#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pstools/common.h"

namespace pstools {

struct IsoEntry {
  uint32_t lba = 0;
  uint32_t size = 0;
  bool is_dir = false;
};

struct IsoRootEntry {
  std::string name;
  uint32_t size = 0;
  bool is_dir = false;
};

class IsoImage {
 public:
  static IsoImage open(const fs::path& path, size_t sector_size, size_t data_offset);
  std::optional<IsoEntry> find(const std::string& path) const;
  std::optional<Bytes> read_file(const std::string& path, uint32_t max_bytes = 4 << 20) const;
  std::vector<IsoRootEntry> root_entries() const;
  std::optional<std::string> volume_id() const;
  bool valid() const { return valid_; }

 private:
  bool read_sector(uint32_t lba, Bytes& out) const;
  std::optional<Bytes> read_extent(const IsoEntry& entry, uint32_t cap) const;
  std::optional<IsoEntry> find_in_dir(const Bytes& dir, const std::string& name) const;
  static std::optional<IsoEntry> record_fields(const uint8_t* rec, size_t len);
  std::optional<IsoEntry> root_;

  fs::path path_;
  size_t sector_size_ = 2048;
  size_t data_offset_ = 0;
  bool valid_ = false;
  uint64_t sectors_ = 0;
  std::string volume_id_;
};

}  // namespace pstools
