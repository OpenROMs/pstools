#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pstools/common.h"

namespace pstools {

constexpr size_t kPbpSegmentCount = 8;

struct PbpSegment {
  uint64_t offset = 0;
  uint64_t size = 0;
};

struct Pbp {
  uint32_t version = 0;
  std::array<PbpSegment, kPbpSegmentCount> segments{};
  uint64_t file_size = 0;
  static Pbp parse(const fs::path& path);
};

struct PbpInfo {
  uint32_t version = 0;
  std::optional<std::string> title;
  std::optional<std::string> disc_id;
  std::optional<std::string> category;
  std::optional<std::string> version_text;
  std::optional<std::string> psar_magic;
  std::array<uint64_t, kPbpSegmentCount> segment_sizes{};
  uint64_t file_size = 0;
};

struct Ps1PbpOptions {
  std::optional<std::string> title;
  std::optional<std::string> disc_id;
  std::optional<fs::path> icon0;
  std::optional<fs::path> pic1;
  std::optional<fs::path> splash;
};

PbpInfo read_pbp_info(const fs::path& path);
void pbp_extract(const fs::path& input, const fs::path& output_dir, bool force, Progress& progress);
void ps1_to_pbp(const fs::path& input, const fs::path& output, const Ps1PbpOptions& options,
                bool force, Progress& progress);

}  // namespace pstools
