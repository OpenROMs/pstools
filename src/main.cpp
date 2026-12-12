#include <algorithm>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "pstools/common.h"
#include "pstools/iso9660.h"
#include "pstools/pbp.h"
#include "pstools/pkg.h"
#include "pstools/ps3.h"

namespace pstools {
namespace {

constexpr const char* kVersion = "1.0.0";

struct Args {
  std::vector<std::string> positional;
  std::map<std::string, std::string> options;
  std::set<std::string> flags;

  bool has(const std::string& name) const { return flags.count(name) || options.count(name); }
  std::string get(const std::string& name, const std::string& fallback = "") const {
    const auto it = options.find(name);
    return it == options.end() ? fallback : it->second;
  }
};

Args parse_args(int argc, char** argv, int start) {
  Args args;
  for (int i = start; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--") {
      for (++i; i < argc; ++i) args.positional.push_back(argv[i]);
      break;
    }
    if (arg.rfind("--", 0) == 0) {
      static const std::set<std::string> boolean_flags = {
          "json", "force", "quiet", "help", "version", "stored", "deflate"};
      std::string name = arg.substr(2);
      const auto eq = name.find('=');
      if (eq != std::string::npos) {
        args.options[name.substr(0, eq)] = name.substr(eq + 1);
      } else if (boolean_flags.count(name)) {
        args.flags.insert(name);
      } else if (i + 1 < argc) {
        args.options[name] = argv[++i];
      } else {
        args.flags.insert(name);
      }
    } else if (arg == "-q") {
      args.flags.insert("quiet");
    } else if (arg == "-f") {
      args.flags.insert("force");
    } else if (arg == "-o") {
      if (i + 1 >= argc) fail("-o needs a value");
      args.options["output"] = argv[++i];
    } else {
      args.positional.push_back(arg);
    }
  }
  return args;
}

Bytes read_prefix(const fs::path& path, size_t count) {
  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot open " + path.string());
  Bytes data(count);
  in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
  data.resize(static_cast<size_t>(in.gcount()));
  return data;
}

void usage() {
  std::cout
      << "pstools " << kVersion << " - PlayStation toolkit\n\n"
      << "Usage:\n"
      << "  pstools ps3-decrypt <input.iso> [output.iso] --key <hex|file> [--force]\n"
      << "  pstools ps3-encrypt <input.iso> [output.iso] --key <hex|file> [--force]\n"
      << "  pstools ps1-to-pbp <input.cue|input.bin> [output.pbp] [--title T] [--disc-id SLUS-99999]\n"
      << "  pstools pbp-extract <input.pbp> [output_dir] [--force]\n"
      << "  pstools pkg-extract <input.pkg> [output_dir] [--force]\n"
      << "  pstools info <input> [--json] [--key <hex|file>]\n\n"
      << "Options:\n"
      << "  --key <hex|file>   User-supplied 16-byte AES key (32 hex digits) or key file.\n"
      << "  --force, -f        Overwrite existing output.\n"
      << "  --quiet, -q        Suppress Progress: lines.\n"
      << "  --json             Machine-readable info output.\n\n"
      << "pstools bundles no Sony keys. Supply your own .dkey/.key material.\n";
}

std::string optional_string(const std::optional<std::string>& value) {
  return value.value_or("");
}

nlohmann::json ps3_json(const Ps3Info& info) {
  nlohmann::json j;
  j["platform"] = "PS3";
  j["format"] = "ISO";
  j["title"] = optional_string(info.title);
  j["title_id"] = optional_string(info.title_id);
  j["region"] = optional_string(info.region);
  j["version"] = optional_string(info.version);
  j["app_ver"] = optional_string(info.app_ver);
  j["resolution"] = optional_string(info.resolution);
  j["sound_format"] = optional_string(info.sound_format);
  j["firmware"] = optional_string(info.firmware);
  j["category"] = optional_string(info.category);
  if (info.parental_level) j["parental_level"] = *info.parental_level;
  j["region_count"] = info.region_count;
  j["total_sectors"] = info.total_sectors;
  j["encrypted_sectors"] = info.encrypted_sectors;
  if (info.encrypted) j["encrypted"] = *info.encrypted;
  else j["encrypted"] = nullptr;
  j["size_bytes"] = info.size_bytes;
  return j;
}

nlohmann::json pkg_json(const PkgInfo& info) {
  nlohmann::json j;
  j["platform"] = info.platform == PkgPlatform::Ps5 ? "PS5" : "PS4";
  j["format"] = "PKG";
  j["image"] = info.image == PkgImage::Cnt ? "cnt" : (info.image == PkgImage::Fih ? "fih" : "lih");
  j["content_id"] = info.content_id;
  j["finalized"] = info.finalized;
  j["drm_type"] = info.drm_type;
  j["content_type"] = info.content_type;
  j["content_flags"] = info.content_flags;
  j["content_type_label"] = optional_string(info.content_type_label);
  j["content_flag_labels"] = info.content_flag_labels;
  j["version_date"] = info.version_date;
  j["title"] = optional_string(info.title);
  j["title_id"] = optional_string(info.title_id);
  j["category"] = optional_string(info.category);
  j["category_label"] = optional_string(info.category_label);
  j["app_ver"] = optional_string(info.app_ver);
  j["version"] = optional_string(info.version);
  j["target_content_version"] = optional_string(info.target_content_version);
  j["system_ver"] = optional_string(info.system_ver);
  j["sdk_version"] = optional_string(info.sdk_version);
  if (info.app_type) j["app_type"] = *info.app_type;
  j["app_type_label"] = optional_string(info.app_type_label);
  if (info.parental_level) j["parental_level"] = *info.parental_level;
  j["application_drm_type"] = optional_string(info.application_drm_type);
  j["creation_date"] = optional_string(info.creation_date);
  j["content_kind"] = optional_string(info.content_kind);
  j["entry_count"] = info.entry_count;
  j["pfs_image_offset"] = info.pfs_image_offset;
  j["pfs_image_size"] = info.pfs_image_size;
  j["package_size"] = info.package_size;
  j["file_size"] = info.file_size;
  nlohmann::json entries = nlohmann::json::array();
  for (const auto& entry : info.entries) {
    entries.push_back({{"id", entry.id}, {"name", entry.name}, {"offset", entry.offset},
                       {"size", entry.size}, {"encrypted", entry.encrypted},
                       {"key_index", entry.key_index}});
  }
  j["entries"] = std::move(entries);
  return j;
}

nlohmann::json pbp_json(const PbpInfo& info) {
  nlohmann::json j;
  j["platform"] = "PSP";
  j["format"] = "PBP";
  j["version"] = info.version;
  j["title"] = optional_string(info.title);
  j["disc_id"] = optional_string(info.disc_id);
  j["category"] = optional_string(info.category);
  j["disc_version"] = optional_string(info.version_text);
  j["psar_magic"] = optional_string(info.psar_magic);
  j["file_size"] = info.file_size;
  nlohmann::json segments = nlohmann::json::object();
  const char* names[8] = {"PARAM.SFO", "ICON0.PNG", "ICON1.PMF", "PIC0.PNG",
                          "PIC1.PNG", "SND0.AT3", "DATA.PSP", "DATA.PSAR"};
  for (size_t i = 0; i < 8; ++i) segments[names[i]] = info.segment_sizes[i];
  j["segments"] = std::move(segments);
  return j;
}

std::optional<nlohmann::json> ps1_iso_json(const fs::path& path) {
  const IsoImage iso = IsoImage::open(path, 2048, 0);
  if (!iso.valid()) return std::nullopt;
  const auto cnf_bytes = iso.read_file("SYSTEM.CNF");
  if (!cnf_bytes) return std::nullopt;
  const std::string text(reinterpret_cast<const char*>(cnf_bytes->data()), cnf_bytes->size());
  auto value = [&](const std::string& key) -> std::optional<std::string> {
    size_t start = 0;
    while (start <= text.size()) {
      size_t end = text.find_first_of("\r\n", start);
      if (end == std::string::npos) end = text.size();
      std::string line = text.substr(start, end - start);
      const auto eq = line.find('=');
      if (eq != std::string::npos) {
        std::string k = line.substr(0, eq);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        if (k == key) {
          std::string v = line.substr(eq + 1);
          while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
          while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\0')) v.pop_back();
          if (!v.empty()) return v;
        }
      }
      if (end == text.size()) break;
      start = end + 1;
    }
    return std::nullopt;
  };
  const auto boot2 = value("BOOT2");
  const auto boot = boot2 ? boot2 : value("BOOT");
  nlohmann::json j;
  j["platform"] = boot2 ? "PS2" : "PS1";
  j["format"] = "ISO";
  j["boot_executable"] = boot.value_or("");
  j["title_id"] = "";
  j["volume_id"] = iso.volume_id().value_or("");
  j["version"] = value("VER").value_or("");
  j["total_sectors"] = path_size(path) / 2048;
  return j;
}

void cmd_info(const Args& args) {
  if (args.positional.empty()) fail("info needs an input file");
  const fs::path input = args.positional[0];
  nlohmann::json output;
  const Bytes first4 = read_prefix(input, 4);
  const bool pbp_magic = first4.size() >= 4 && std::memcmp(first4.data(), "\0PBP", 4) == 0;
  if (ends_with_ci(input.string(), ".pbp") || pbp_magic) {
    output = pbp_json(read_pbp_info(input));
  } else if (is_pkg_file(input)) {
    output = pkg_json(read_pkg_info(input));
  } else {
    try {
      const auto key = args.options.count("key") ? std::optional<std::string>(args.get("key")) : std::nullopt;
      output = ps3_json(read_ps3_info(input, key));
    } catch (const Error&) {
      const auto ps1 = ps1_iso_json(input);
      if (!ps1) throw;
      output = *ps1;
    }
  }
  if (args.flags.count("json") || args.options.count("json")) {
    std::cout << output.dump(2) << "\n";
  } else {
    for (auto it = output.begin(); it != output.end(); ++it) {
      if (it.key() == "entries" || it.key() == "segments") continue;
      std::cout << it.key() << ": " << it.value().dump() << "\n";
    }
    if (output.contains("entries")) {
      std::cout << "entries: " << output["entries"].size() << "\n";
    }
  }
}

}  // namespace
}  // namespace pstools

int main(int argc, char** argv) {
  using namespace pstools;
  try {
    if (argc < 2) {
      usage();
      return 0;
    }
    const std::string command = argv[1];
    if (command == "--help" || command == "-h" || command == "help") {
      usage();
      return 0;
    }
    if (command == "--version" || command == "version") {
      std::cout << kVersion << "\n";
      return 0;
    }
    const Args args = parse_args(argc, argv, 2);
    Progress progress(args.flags.count("quiet") > 0);
    const bool force = args.flags.count("force") > 0;
    if (command == "ps3-decrypt" || command == "ps3-encrypt") {
      if (args.positional.empty()) fail(command + " needs an input ISO");
      const fs::path input = args.positional[0];
      fs::path output = args.positional.size() > 1 ? fs::path(args.positional[1])
                                                  : input.parent_path() / (basename_no_ext(input) + (command == "ps3-decrypt" ? ".decrypted.iso" : ".encrypted.iso"));
      const std::optional<std::string> key = args.options.count("key") ? std::optional<std::string>(args.get("key"))
                                          : args.options.count("key-file") ? std::optional<std::string>(args.get("key-file"))
                                                                           : std::nullopt;
      if (command == "ps3-decrypt") ps3_decrypt_file(input, output, key, force, progress);
      else ps3_encrypt_file(input, output, key, force, progress);
      return 0;
    }
    if (command == "ps1-to-pbp") {
      if (args.positional.empty()) fail("ps1-to-pbp needs a .cue or .bin input");
      const fs::path input = args.positional[0];
      const fs::path output = args.positional.size() > 1 ? fs::path(args.positional[1])
                                                        : input.parent_path() / "EBOOT.PBP";
      Ps1PbpOptions options;
      if (args.options.count("title")) options.title = args.get("title");
      if (args.options.count("disc-id")) options.disc_id = args.get("disc-id");
      if (args.options.count("icon")) options.icon0 = fs::path(args.get("icon"));
      if (args.options.count("pic1")) options.pic1 = fs::path(args.get("pic1"));
      if (args.options.count("splash")) options.splash = fs::path(args.get("splash"));
      ps1_to_pbp(input, output, options, force, progress);
      return 0;
    }
    if (command == "pbp-extract") {
      if (args.positional.empty()) fail("pbp-extract needs an EBOOT.PBP");
      const fs::path input = args.positional[0];
      const fs::path output = args.positional.size() > 1 ? fs::path(args.positional[1])
                                                        : input.parent_path() / (basename_no_ext(input) + "_extracted");
      pbp_extract(input, output, force, progress);
      return 0;
    }
    if (command == "pkg-extract") {
      if (args.positional.empty()) fail("pkg-extract needs a .pkg");
      const fs::path input = args.positional[0];
      const fs::path output = args.positional.size() > 1 ? fs::path(args.positional[1])
                                                        : input.parent_path() / (basename_no_ext(input) + "_extracted");
      pkg_extract(input, output, force, progress);
      return 0;
    }
    if (command == "info") {
      cmd_info(args);
      return 0;
    }
    fail("unknown command: " + command);
  } catch (const std::exception& error) {
    std::cerr << "pstools: error: " << error.what() << "\n";
    return 1;
  }
}
