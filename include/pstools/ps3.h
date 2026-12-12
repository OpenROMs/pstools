#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pstools/common.h"
#include "pstools/crypto.h"

namespace pstools {

constexpr uint32_t kPs3SectorSize = 2048;

struct Ps3Region {
  uint32_t start = 0;
  uint32_t last = 0;
  bool plain = true;
};

struct Ps3RegionTable {
  std::vector<Ps3Region> regions;
  uint32_t total_sectors = 0;
};

struct Ps3Info {
  std::optional<std::string> title;
  std::optional<std::string> title_id;
  std::optional<std::string> region;
  std::optional<std::string> version;
  std::optional<std::string> app_ver;
  std::optional<std::string> resolution;
  std::optional<std::string> sound_format;
  std::optional<std::string> firmware;
  std::optional<std::string> category;
  std::optional<uint32_t> parental_level;
  std::optional<bool> encrypted;
  size_t region_count = 0;
  uint32_t total_sectors = 0;
  uint64_t encrypted_sectors = 0;
  uint64_t size_bytes = 0;
};

Ps3RegionTable parse_ps3_region_table(const Bytes& sector0);
Ps3Info read_ps3_info(const fs::path& path, const std::optional<std::string>& key = std::nullopt);

void ps3_decrypt_file(const fs::path& input, const fs::path& output,
                      const std::optional<std::string>& key, bool force, Progress& progress);
void ps3_encrypt_file(const fs::path& input, const fs::path& output,
                      const std::optional<std::string>& key, bool force, Progress& progress);

std::optional<std::string> ps3_region_from_title_id(const std::string& id);

}  // namespace pstools
