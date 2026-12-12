#include "pstools/pkg.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "pstools/sfo.h"

namespace pstools {

namespace {
constexpr uint32_t kCntMagic = 0x7F434E54;  // \x7FCNT
constexpr uint32_t kFihMagic = 0x7F464948;  // \x7FFIH
constexpr uint32_t kLihMagic = 0x7F4C4948;  // \x7FLIH
constexpr size_t kHeaderLen = 0x1000;
constexpr size_t kMinHeaderLen = 0x440;
constexpr size_t kEntryLen = 0x20;
constexpr uint32_t kMaxEntryCount = 0x10000;
constexpr uint32_t kEntryNameTable = 0x0200;
constexpr uint32_t kEntryParamSfo = 0x1000;
constexpr uint32_t kEntryParamJson = 0x2000;
constexpr uint64_t kMaxNameTableBytes = 1 << 20;
constexpr uint64_t kMaxSfoBytes = 1 << 20;
constexpr uint64_t kMaxJsonBytes = 4 << 20;

struct RawEntry {
  PkgEntry entry;
  uint32_t name_offset = 0;
};

struct CntFile {
  std::ifstream in;
  uint64_t file_size = 0;
  uint64_t base = 0;
  PkgImage image = PkgImage::Cnt;
  std::optional<bool> signed_image;
  std::vector<RawEntry> raw_entries;
  std::vector<PkgEntry> entries;
  uint32_t entry_count = 0;
  bool has_param_json = false;
  bool finalized = false;
  std::string content_id;
  uint32_t drm_type = 0;
  uint32_t content_type = 0;
  uint32_t content_flags = 0;
  uint32_t version_date = 0;
  uint64_t pfs_image_offset = 0;
  uint64_t pfs_image_size = 0;
  uint64_t package_size = 0;
};

Bytes read_at(std::ifstream& in, uint64_t offset, uint64_t size) {
  if (size > (1ull << 31)) fail("refusing an implausible read size");
  Bytes data(static_cast<size_t>(size));
  in.clear();
  in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!data.empty()) in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!in || static_cast<uint64_t>(in.gcount()) != size) fail("short read at offset " + std::to_string(offset));
  return data;
}

std::optional<Bytes> try_read_at(std::ifstream& in, uint64_t offset, uint64_t size, uint64_t file_size) {
  if (size == 0 || offset > file_size || size > file_size - offset) return std::nullopt;
  try {
    return read_at(in, offset, size);
  } catch (const Error&) {
    return std::nullopt;
  }
}

std::string safe_name(const PkgEntry& entry) {
  std::string name = entry.name;
  std::replace(name.begin(), name.end(), '\\', '/');
  std::string out;
  std::string part;
  auto flush = [&]() {
    if (part.empty() || part == "." || part == "..") {
      part.clear();
      return;
    }
    if (!out.empty()) out += '/';
    out += part;
    part.clear();
  };
  for (char c : name) {
    if (c == '/') flush();
    else if (c != '\0') part.push_back(c);
  }
  flush();
  if (out.empty()) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "entry_%04x.bin", entry.id);
    out = buf;
  }
  return out;
}

std::string content_type_label(uint32_t type) {
  switch (type) {
    case 0x1A: return "PS4 game data";
    case 0x1B: return "PS4 additional content";
    case 0x1C: return "PS4 additional content (no data)";
    case 0x1E: return "PS4 delta patch";
    case 0x20: return "PS5 game data";
    default: return "";
  }
}

std::vector<std::string> content_flag_labels(uint32_t flags) {
  const std::pair<uint32_t, const char*> bits[] = {
      {0x00020000, "GD_BASE"}, {0x00100000, "FIRST_PATCH"}, {0x00200000, "PATCHGO"},
      {0x00400000, "REMASTER"}, {0x00800000, "PS_CLOUD"}, {0x02000000, "GD_AC"},
      {0x04000000, "NON_GAME"}};
  std::vector<std::string> out;
  for (const auto& [bit, label] : bits) if (flags & bit) out.push_back(label);
  if ((flags & 0x41000000) == 0x41000000) out.push_back("DELTA_PATCH");
  else if ((flags & 0x60000000) == 0x60000000) out.push_back("CUMULATIVE_PATCH");
  else if (flags & 0x40000000) out.push_back("SUBSEQUENT_PATCH");
  return out;
}

std::optional<std::string> category_label(const std::string& category) {
  static const std::map<std::string, std::string> labels = {
      {"gd", "Game"}, {"gda", "System application"}, {"gdc", "Non-game application"},
      {"gdd", "Background application"}, {"gde", "Non-game mini application"},
      {"gdk", "Video service web application"}, {"gdl", "PS Cloud beta application"},
      {"gdO", "PS2 Classic"}, {"gp", "Game patch"}, {"gpc", "Non-game application patch"},
      {"gpd", "Background application patch"}, {"gpe", "Non-game mini application patch"},
      {"gpk", "Video service web application patch"}, {"gpl", "PS Cloud beta application patch"},
      {"ac", "Additional content"}, {"sd", "Save data"}, {"bd", "Blu-ray disc"}};
  const auto it = labels.find(category);
  if (it == labels.end()) return std::nullopt;
  return it->second;
}

std::optional<std::string> app_type_label(uint32_t type) {
  switch (type) {
    case 1: return "Paid standalone full";
    case 2: return "Upgradable";
    case 3: return "Demo";
    case 4: return "Freemium";
    default: return std::nullopt;
  }
}

std::string bcd_version(uint32_t raw) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%02X.%02X", (raw >> 24) & 0xFF, (raw >> 16) & 0xFF);
  return buf;
}

std::optional<std::string> hex_version(const std::string& raw) {
  std::string digits = raw;
  if (digits.rfind("0x", 0) == 0 || digits.rfind("0X", 0) == 0) digits = digits.substr(2);
  if (digits.size() < 4) return std::nullopt;
  try {
    const uint16_t word = static_cast<uint16_t>(std::stoul(digits.substr(0, 4), nullptr, 16));
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02X.%02X", word >> 8, word & 0xFF);
    return std::string(buf);
  } catch (...) {
    return std::nullopt;
  }
}

std::string name_for_id(uint32_t id) {
  if (id >= 0x1201 && id <= 0x121F) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "icon0_%02u.png", id - 0x1201);
    return buf;
  }
  if (id >= 0x1241 && id <= 0x125F) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "pic1_%02u.png", id - 0x1241);
    return buf;
  }
  static const std::map<uint32_t, const char*> names = {
      {0x0001, "digests"}, {0x0010, "entry_keys"}, {0x0020, "image_key"},
      {0x0080, "general_digests"}, {0x0100, "metas"}, {0x0200, "entry_names"},
      {0x0400, "license.dat"}, {0x0401, "license.info"}, {0x0402, "nptitle.dat"},
      {0x0403, "npbind.dat"}, {0x0404, "selfinfo.dat"}, {0x0406, "imageinfo.dat"},
      {0x0407, "target-deltainfo.dat"}, {0x0408, "origin-deltainfo.dat"},
      {0x0409, "psreserved.dat"}, {0x1000, "param.sfo"}, {0x1001, "playgo-chunk.dat"},
      {0x1002, "playgo-chunk.sha"}, {0x1003, "playgo-manifest.xml"},
      {0x1004, "pronunciation.xml"}, {0x1005, "pronunciation.sig"},
      {0x1006, "pic1.png"}, {0x1007, "pubtoolinfo.dat"}, {0x1008, "app/playgo-chunk.dat"},
      {0x1009, "app/playgo-chunk.sha"}, {0x100A, "app/playgo-manifest.xml"},
      {0x100B, "shareparam.json"}, {0x100C, "shareoverlayimage.png"},
      {0x100D, "save_data.png"}, {0x100E, "shareprivacyguardimage.png"},
      {0x1200, "icon0.png"}, {0x1220, "pic0.png"}, {0x1240, "snd0.at9"},
      {0x1260, "changeinfo/changeinfo.xml"}, {0x1280, "icon0.dds"},
      {0x12A0, "pic0.dds"}, {0x12C0, "pic1.dds"}, {0x2000, "param.json"},
      {0x2010, "playgo_hash_table"}, {0x2011, "playgo_ficm"}};
  const auto it = names.find(id);
  return it == names.end() ? "" : it->second;
}

CntFile open_cnt(const fs::path& path) {
  CntFile cnt;
  cnt.file_size = path_size(path);
  cnt.in.open(path, std::ios::binary);
  if (!cnt.in) fail("cannot open " + path.string());
  const Bytes outer = read_at(cnt.in, 0, 0x60);
  const uint32_t magic = be32(outer.data());
  uint64_t base = 0;
  if (magic == kCntMagic) {
    cnt.image = PkgImage::Cnt;
  } else if (magic == kFihMagic || magic == kLihMagic) {
    cnt.image = magic == kFihMagic ? PkgImage::Fih : PkgImage::Lih;
    cnt.signed_image = outer[5] == 0x80;
    const uint64_t slot = (cnt.image == PkgImage::Lih && le16(outer.data() + 6) == 1) ? 0x30 : 0x58;
    base = le64(outer.data() + slot);
    cnt.pfs_image_offset = le64(outer.data() + 0x10);
    cnt.pfs_image_size = le64(outer.data() + 0x18);
  } else {
    fail("not a PS4/PS5 PKG: missing \\x7FCNT / \\x7FFIH / \\x7FLIH magic");
  }
  cnt.base = base;
  if (base > cnt.file_size || base + kMinHeaderLen > cnt.file_size) fail("PKG container base is outside the file");
  const Bytes head = read_at(cnt.in, base, kHeaderLen);
  if (be32(head.data()) != kCntMagic) fail("PKG container magic missing at its base offset");
  cnt.entry_count = be32(head.data() + 0x10);
  if (cnt.entry_count > kMaxEntryCount) fail("PKG entry count exceeds cap");
  const uint64_t table_offset = base + be32(head.data() + 0x18);
  const uint64_t table_bytes = static_cast<uint64_t>(cnt.entry_count) * kEntryLen;
  if (table_offset > cnt.file_size || table_bytes > cnt.file_size - table_offset) fail("PKG entry table runs past end of file");
  const Bytes table = read_at(cnt.in, table_offset, table_bytes);
  cnt.raw_entries.reserve(cnt.entry_count);
  for (uint32_t i = 0; i < cnt.entry_count; ++i) {
    const uint8_t* rec = table.data() + i * kEntryLen;
    RawEntry raw;
    raw.entry.id = be32(rec);
    raw.name_offset = be32(rec + 4);
    raw.entry.encrypted = (be32(rec + 8) & 0x80000000u) != 0;
    raw.entry.key_index = static_cast<uint8_t>((be32(rec + 0x0C) & 0xF000u) >> 12);
    raw.entry.offset = base + be32(rec + 0x10);
    raw.entry.size = be32(rec + 0x14);
    cnt.has_param_json |= raw.entry.id == kEntryParamJson;
    if (raw.entry.offset > cnt.file_size || raw.entry.size > cnt.file_size - raw.entry.offset) continue;
    cnt.raw_entries.push_back(raw);
  }
  cnt.finalized = (be32(head.data() + 4) & 0x80000000u) != 0;
  cnt.content_id = cstr(head.data() + 0x40, 0x24);
  cnt.drm_type = be32(head.data() + 0x70);
  cnt.content_type = be32(head.data() + 0x74);
  cnt.content_flags = be32(head.data() + 0x78);
  cnt.version_date = be32(head.data() + 0x80);
  if (cnt.image == PkgImage::Cnt) {
    cnt.pfs_image_offset = be64(head.data() + 0x410);
    cnt.pfs_image_size = be64(head.data() + 0x418);
  }
  cnt.package_size = be64(head.data() + 0x430);

  std::vector<uint8_t> names;
  for (const auto& raw : cnt.raw_entries) {
    if (raw.entry.id == kEntryNameTable && !raw.entry.encrypted) {
      const auto data = try_read_at(cnt.in, raw.entry.offset, raw.entry.size, cnt.file_size);
      if (data && data->size() <= kMaxNameTableBytes) names = *data;
      break;
    }
  }
  for (const auto& raw : cnt.raw_entries) {
    PkgEntry entry = raw.entry;
    if (raw.name_offset != 0 && raw.name_offset < names.size()) {
      entry.name = cstr(names.data() + raw.name_offset, names.size() - raw.name_offset);
    }
    if (entry.name.empty()) entry.name = name_for_id(entry.id);
    cnt.entries.push_back(entry);
  }
  return cnt;
}

std::optional<Bytes> read_entry(CntFile& cnt, const PkgEntry& entry, uint64_t cap) {
  if (entry.encrypted || entry.size == 0 || entry.size > cap) return std::nullopt;
  return try_read_at(cnt.in, entry.offset, entry.size, cnt.file_size);
}

const PkgEntry* find_entry(const CntFile& cnt, uint32_t id, const std::string& name) {
  for (const auto& entry : cnt.entries) {
    if (!entry.encrypted && !entry.name.empty() && lower(entry.name) == lower(name)) return &entry;
  }
  for (const auto& entry : cnt.entries) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

}  // namespace

bool is_pkg_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  uint8_t magic[4] = {};
  in.read(reinterpret_cast<char*>(magic), 4);
  if (!in) return false;
  const uint32_t value = be32(magic);
  return value == kCntMagic || value == kFihMagic || value == kLihMagic;
}

PkgInfo read_pkg_info(const fs::path& path) {
  CntFile cnt = open_cnt(path);
  PkgInfo info;
  info.image = cnt.image;
  info.signed_image = cnt.signed_image;
  info.finalized = cnt.finalized;
  info.content_id = cnt.content_id;
  info.drm_type = cnt.drm_type;
  info.content_type = cnt.content_type;
  info.content_flags = cnt.content_flags;
  info.content_type_label = content_type_label(cnt.content_type);
  info.content_flag_labels = content_flag_labels(cnt.content_flags);
  info.version_date = cnt.version_date;
  info.entry_count = cnt.entry_count;
  info.entries = cnt.entries;
  info.pfs_image_offset = cnt.pfs_image_offset;
  info.pfs_image_size = cnt.pfs_image_size;
  info.package_size = cnt.package_size == 0 ? cnt.file_size : cnt.package_size;
  info.file_size = cnt.file_size;
  info.platform = (cnt.image != PkgImage::Cnt || cnt.has_param_json || cnt.content_type == 0x20)
                      ? PkgPlatform::Ps5 : PkgPlatform::Ps4;

  if (const auto* entry = find_entry(cnt, kEntryParamSfo, "param.sfo")) {
    if (const auto data = read_entry(cnt, *entry, kMaxSfoBytes)) {
      try {
        const Sfo sfo = Sfo::parse(*data);
        if (const auto v = sfo.get_str("TITLE")) info.title = *v;
        if (const auto v = sfo.get_str("TITLE_ID")) info.title_id = *v;
        if (const auto v = sfo.get_str("CATEGORY")) info.category = *v;
        if (const auto v = sfo.get_str("APP_VER")) info.app_ver = *v;
        if (const auto v = sfo.get_str("VERSION")) info.version = *v;
        if (const auto v = sfo.get_u32("SYSTEM_VER")) info.system_ver = bcd_version(*v);
        if (const auto v = sfo.get_u32("APP_TYPE")) {
          info.app_type = *v;
          info.app_type_label = app_type_label(*v);
        }
        if (const auto v = sfo.get_u32("PARENTAL_LEVEL")) info.parental_level = *v;
        if (const auto v = sfo.get_u32("EMU_VERSION")) info.emu_version = *v;
        if (info.content_id.empty()) {
          if (const auto v = sfo.get_str("CONTENT_ID")) info.content_id = *v;
        }
      } catch (const Error&) {
      }
    }
  }

  if (const auto* entry = find_entry(cnt, kEntryParamJson, "param.json")) {
    if (const auto data = read_entry(cnt, *entry, kMaxJsonBytes)) {
      try {
        const auto json = nlohmann::json::parse(data->begin(), data->end());
        auto str = [&](const char* key) -> std::optional<std::string> {
          if (!json.contains(key) || !json[key].is_string()) return std::nullopt;
          return json[key].get<std::string>();
        };
        if (const auto v = str("titleId")) info.title_id = *v;
        if (const auto v = str("contentVersion")) info.version = *v;
        if (const auto v = str("targetContentVersion")) info.target_content_version = *v;
        if (const auto v = str("masterVersion")) info.app_ver = *v;
        if (const auto v = str("applicationDrmType")) info.application_drm_type = *v;
        if (const auto v = str("requiredSystemSoftwareVersion")) info.system_ver = hex_version(*v);
        if (const auto v = str("sdkVersion")) info.sdk_version = hex_version(*v);
        if (info.content_id.empty()) {
          if (const auto v = str("contentId")) info.content_id = *v;
        }
        if (json.contains("applicationCategoryType") && json["applicationCategoryType"].is_number_unsigned()) {
          info.app_type = json["applicationCategoryType"].get<uint32_t>();
        }
        if (json.contains("pubtools") && json["pubtools"].is_object()) {
          if (json["pubtools"].contains("creationDate") && json["pubtools"]["creationDate"].is_string()) {
            info.creation_date = json["pubtools"]["creationDate"].get<std::string>();
          }
        }
        if (json.contains("localizedParameters") && json["localizedParameters"].is_object()) {
          const auto& loc = json["localizedParameters"];
          std::string lang;
          if (loc.contains("defaultLanguage") && loc["defaultLanguage"].is_string()) {
            lang = loc["defaultLanguage"].get<std::string>();
          }
          auto title_of = [&](const std::string& code) -> std::optional<std::string> {
            if (!loc.contains(code) || !loc[code].is_object()) return std::nullopt;
            const auto& obj = loc[code];
            if (!obj.contains("titleName") || !obj["titleName"].is_string()) return std::nullopt;
            return obj["titleName"].get<std::string>();
          };
          if (const auto v = title_of(lang)) info.title = *v;
          if (!info.title) if (const auto v = title_of("en-US")) info.title = *v;
          if (!info.title) {
            for (const auto& [key, value] : loc.items()) {
              if (value.is_object() && value.contains("titleName") && value["titleName"].is_string()) {
                info.title = value["titleName"].get<std::string>();
                break;
              }
            }
          }
        }
      } catch (...) {
      }
    }
  }

  if (info.category) info.category_label = category_label(*info.category);
  if (info.app_type && !info.app_type_label) info.app_type_label = app_type_label(*info.app_type);
  info.content_kind = "Unknown";
  if (info.platform == PkgPlatform::Ps5) {
    if (info.application_drm_type && *info.application_drm_type == "demo") info.content_kind = "Demo";
    else if ((info.content_flags & 0x00100000) || (info.content_flags & 0x40000000) ||
             info.target_content_version.has_value()) info.content_kind = "Update";
    else info.content_kind = "Game";
  } else if (info.category) {
    const std::string& cat = *info.category;
    if (cat == "gd" || cat == "gdc" || cat == "gde" || cat == "gdk" || cat == "gdl" || cat == "gdO") info.content_kind = "Game";
    else if (cat == "gda" || cat == "gdd") info.content_kind = "System";
    else if (cat == "ac") info.content_kind = "DLC";
    else if (cat.rfind("gp", 0) == 0) info.content_kind = "Update";
  }
  return info;
}

void pkg_extract(const fs::path& input, const fs::path& output_dir, bool force, Progress& progress) {
  CntFile cnt = open_cnt(input);
  if (!force && fs::exists(output_dir)) {
    std::error_code ec;
    if (!fs::is_empty(output_dir, ec)) fail(output_dir.string() + " already exists (use --force)");
  }
  std::error_code ec;
  fs::create_directories(output_dir, ec);
  if (ec) fail("cannot create " + output_dir.string() + ": " + ec.message());

  uint64_t total = 0;
  for (const auto& entry : cnt.entries) total += entry.size;
  if (cnt.pfs_image_size > 0) total += cnt.pfs_image_size;
  progress.start(total, "Extracting PKG");

  uint64_t done = 0;
  nlohmann::json manifest;
  manifest["content_id"] = cnt.content_id;
  manifest["platform"] = (cnt.image == PkgImage::Cnt && !cnt.has_param_json) ? "PS4" : "PS5";
  manifest["entries"] = nlohmann::json::array();

  for (const auto& entry : cnt.entries) {
    std::string name = safe_name(entry);
    if (entry.encrypted) name += ".enc";
    const fs::path target = output_dir / name;
    ensure_parent(target);
    const auto data = try_read_at(cnt.in, entry.offset, entry.size, cnt.file_size);
    if (data) write_file(target, *data);
    manifest["entries"].push_back({{"id", entry.id}, {"name", name}, {"size", entry.size},
                                   {"encrypted", entry.encrypted}, {"offset", entry.offset}});
    done += entry.size;
    progress.update(done);
  }

  if (cnt.pfs_image_offset > 0 && cnt.pfs_image_size > 0) {
    const auto pfs = try_read_at(cnt.in, cnt.pfs_image_offset, cnt.pfs_image_size, cnt.file_size);
    if (pfs) write_file(output_dir / "pfs.img", *pfs);
    done += cnt.pfs_image_size;
    progress.update(done);
  }

  const std::string manifest_text = manifest.dump(2);
  write_file(output_dir / "pkg.json", Bytes(manifest_text.begin(), manifest_text.end()));
  progress.finish();
}

}  // namespace pstools
