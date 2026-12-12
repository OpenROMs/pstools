#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pstools/common.h"

namespace pstools {

enum class PkgImage { Cnt, Fih, Lih };
enum class PkgPlatform { Ps4, Ps5 };

struct PkgEntry {
  uint32_t id = 0;
  std::string name;
  uint64_t offset = 0;
  uint64_t size = 0;
  bool encrypted = false;
  uint8_t key_index = 0;
};

struct PkgInfo {
  PkgPlatform platform = PkgPlatform::Ps4;
  PkgImage image = PkgImage::Cnt;
  std::optional<bool> signed_image;
  bool finalized = false;
  std::string content_id;
  uint32_t drm_type = 0;
  uint32_t content_type = 0;
  uint32_t content_flags = 0;
  std::optional<std::string> content_type_label;
  std::vector<std::string> content_flag_labels;
  uint32_t version_date = 0;
  std::optional<std::string> title;
  std::optional<std::string> title_id;
  std::optional<std::string> category;
  std::optional<std::string> category_label;
  std::optional<std::string> app_ver;
  std::optional<std::string> version;
  std::optional<std::string> target_content_version;
  std::optional<std::string> system_ver;
  std::optional<std::string> sdk_version;
  std::optional<uint32_t> app_type;
  std::optional<std::string> app_type_label;
  std::optional<uint32_t> parental_level;
  std::optional<uint32_t> emu_version;
  std::optional<std::string> application_drm_type;
  std::optional<std::string> creation_date;
  std::optional<std::string> content_kind;
  uint32_t entry_count = 0;
  std::vector<PkgEntry> entries;
  uint64_t pfs_image_offset = 0;
  uint64_t pfs_image_size = 0;
  uint64_t package_size = 0;
  uint64_t file_size = 0;
};

PkgInfo read_pkg_info(const fs::path& path);
bool is_pkg_file(const fs::path& path);
void pkg_extract(const fs::path& input, const fs::path& output_dir, bool force, Progress& progress);

}  // namespace pstools
