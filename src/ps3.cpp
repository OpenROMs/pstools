#include "pstools/ps3.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <set>

#include "pstools/iso9660.h"
#include "pstools/sfo.h"

namespace pstools {

namespace {
constexpr uint32_t kChunkSectors = 512;

std::array<uint8_t, 16> sector_iv(uint32_t lba) {
  std::array<uint8_t, 16> iv{};
  iv[12] = static_cast<uint8_t>(lba >> 24);
  iv[13] = static_cast<uint8_t>(lba >> 16);
  iv[14] = static_cast<uint8_t>(lba >> 8);
  iv[15] = static_cast<uint8_t>(lba);
  return iv;
}

bool looks_like_ciphertext(const uint8_t* sector) {
  bool seen[256] = {};
  for (size_t i = 0; i < kPs3SectorSize; ++i) seen[sector[i]] = true;
  size_t distinct = 0;
  for (bool b : seen) distinct += b ? 1 : 0;
  return distinct >= 250;
}


std::optional<Key128> pick_key(const Ps3RegionTable& table, const fs::path& input,
                               const std::vector<Key128>& keys) {
  if (keys.empty()) return std::nullopt;
  const Ps3Region* encrypted = nullptr;
  for (const auto& region : table.regions) {
    if (!region.plain) {
      encrypted = &region;
      break;
    }
  }
  if (!encrypted) return keys.front();

  std::ifstream in(input, std::ios::binary);
  if (!in) fail("cannot open " + input.string());
  const uint32_t probes[] = {encrypted->start, encrypted->last};
  for (uint32_t lba : probes) {
    std::array<uint8_t, kPs3SectorSize> sector{};
    in.seekg(static_cast<std::streamoff>(lba) * kPs3SectorSize, std::ios::beg);
    in.read(reinterpret_cast<char*>(sector.data()), sector.size());
    if (!in) continue;
    if (!looks_like_ciphertext(sector.data())) continue;
    for (const auto& key : keys) {
      auto probe = sector;
      Aes128Cbc aes(key);
      const auto iv = sector_iv(lba);
      aes.decrypt(iv.data(), probe.data(), probe.size());
      if (!looks_like_ciphertext(probe.data())) return key;
    }
  }
  return std::nullopt;
}

void process_file(const fs::path& input, const fs::path& output, const std::vector<Key128>& keys,
                  bool decrypt, bool force, Progress& progress) {
  if (!force && fs::exists(output)) fail(output.string() + " already exists (use --force)");
  const uint64_t input_size = path_size(input);
  if (input_size < kPs3SectorSize) fail("input is too small to hold a PS3 region table");

  std::ifstream in(input, std::ios::binary);
  if (!in) fail("cannot open " + input.string());
  std::array<uint8_t, kPs3SectorSize> sector0{};
  in.read(reinterpret_cast<char*>(sector0.data()), sector0.size());
  if (!in) fail("cannot read sector 0 from " + input.string());
  const Ps3RegionTable table = parse_ps3_region_table(Bytes(sector0.begin(), sector0.end()));
  const uint64_t expected = static_cast<uint64_t>(table.total_sectors) * kPs3SectorSize;
  if (input_size < expected) fail("input is smaller than the region table span");
  if (keys.empty()) fail("a PS3 disc key is required");

  Key128 key{};
  if (decrypt) {
    const auto picked = pick_key(table, input, keys);
    if (!picked) fail("no supplied key decrypts this disc (wrong key, or the image is already decrypted)");
    key = *picked;
  } else {
    key = keys.front();
  }

  ensure_parent(output);
  std::ofstream out(output, std::ios::binary | std::ios::trunc);
  if (!out) fail("cannot create " + output.string());
  Aes128Cbc aes(key);
  progress.start(expected, decrypt ? "Decrypting PS3 ISO" : "Encrypting PS3 ISO");

  uint64_t done = 0;
  for (const auto& region : table.regions) {
    uint32_t lba = region.start;
    while (lba <= region.last) {
      const uint32_t sectors = std::min<uint32_t>(kChunkSectors, region.last - lba + 1);
      Bytes buffer(static_cast<size_t>(sectors) * kPs3SectorSize);
      in.seekg(static_cast<std::streamoff>(lba) * kPs3SectorSize, std::ios::beg);
      in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
      if (!in) fail("short read at LBA " + std::to_string(lba));
      if (!region.plain) {
        for (uint32_t i = 0; i < sectors; ++i) {
          const uint32_t current_lba = lba + i;
          const auto iv = sector_iv(current_lba);
          uint8_t* at = buffer.data() + static_cast<size_t>(i) * kPs3SectorSize;
          if (decrypt) {
            aes.decrypt(iv.data(), at, kPs3SectorSize);
          } else {
            aes.encrypt(iv.data(), at, kPs3SectorSize);
          }
        }
      }
      out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
      if (!out) fail("cannot write " + output.string());
      done += buffer.size();
      progress.update(done);
      lba += sectors;
    }
  }
  progress.finish();
}

std::optional<std::string> decode_flags(uint32_t bits, const std::vector<std::pair<uint32_t, std::string>>& flags) {
  std::vector<std::string> parts;
  for (const auto& [bit, label] : flags) {
    if (bits & bit) parts.push_back(label);
  }
  if (parts.empty()) return std::nullopt;
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) out += ", ";
    out += parts[i];
  }
  return out;
}

std::optional<std::string> decode_resolution(uint32_t bits) {
  return decode_flags(bits, {{0x01, "480"}, {0x02, "576"}, {0x04, "720"}, {0x08, "1080"}});
}

std::optional<std::string> decode_sound_format(uint32_t bits) {
  return decode_flags(bits, {{0x01, "LPCM 2.0"}, {0x04, "LPCM 5.1"}, {0x10, "LPCM 7.1"},
                             {0x100, "Dolby Digital 5.1"}, {0x200, "DTS 5.1"}});
}

}  // namespace

Ps3RegionTable parse_ps3_region_table(const Bytes& sector0) {
  if (sector0.size() < 4) fail("PS3 sector 0 is shorter than 4 bytes");
  const uint32_t n = be32(sector0.data());
  if (n == 0) fail("PS3 region count is zero");
  const uint64_t total_regions = 2ull * n - 1;
  const uint64_t need = 0x0Cull + total_regions * 4;
  if (need > sector0.size()) fail("PS3 region count exceeds sector 0 bounds");

  Ps3RegionTable table;
  table.regions.reserve(static_cast<size_t>(total_regions));
  uint32_t lba = 0;
  bool plain = true;
  for (uint64_t j = 0; j < total_regions; ++j) {
    const uint32_t v = be32(sector0.data() + 0x0C + j * 4);
    const uint32_t last = plain ? v : v - 1;
    if (!plain && v == 0) fail("PS3 encrypted region ends before sector 0");
    if (last < lba) fail("PS3 region ends before its start");
    table.regions.push_back({lba, last, plain});
    if (last == UINT32_MAX) fail("PS3 region ends at the last addressable sector");
    lba = last + 1;
    plain = !plain;
  }
  table.total_sectors = lba;
  return table;
}

std::optional<std::string> ps3_region_from_title_id(const std::string& id) {
  if (id.size() < 4) return std::nullopt;
  if (!(id[0] == 'B' && (id[1] == 'L' || id[1] == 'C'))) return std::nullopt;
  switch (id[2]) {
    case 'E': return "Europe";
    case 'U': return "USA";
    case 'J': return "Japan";
    case 'A':
    case 'K': return "Asia";
    default: return std::nullopt;
  }
}

Ps3Info read_ps3_info(const fs::path& path, const std::optional<std::string>& key) {
  (void)key;
  Ps3Info info;
  info.size_bytes = path_size(path);
  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot open " + path.string());
  std::array<uint8_t, kPs3SectorSize> sector0{};
  in.read(reinterpret_cast<char*>(sector0.data()), sector0.size());
  if (!in) fail("cannot read PS3 sector 0");
  const auto table = parse_ps3_region_table(Bytes(sector0.begin(), sector0.end()));
  info.region_count = table.regions.size();
  info.total_sectors = table.total_sectors;
  for (const auto& region : table.regions) {
    if (!region.plain) info.encrypted_sectors += static_cast<uint64_t>(region.last - region.start + 1);
  }

  const IsoImage iso = IsoImage::open(path, 2048, 0);
  if (iso.valid()) {
    if (const auto sfb_bytes = iso.read_file("PS3_DISC.SFB")) {
      try {
        const Sfb sfb = Sfb::parse(*sfb_bytes);
        if (const auto v = sfb.get("VERSION")) info.version = *v;
        if (const auto v = sfb.get("TITLE_ID")) info.title_id = *v;
      } catch (const Error&) {
      }
    }
    if (const auto sfo_bytes = iso.read_file("PS3_GAME/PARAM.SFO")) {
      try {
        const Sfo sfo = Sfo::parse(*sfo_bytes);
        if (const auto v = sfo.get_str("TITLE")) info.title = *v;
        if (const auto v = sfo.get_str("TITLE_ID")) info.title_id = *v;
        if (const auto v = sfo.get_str("VERSION")) info.version = *v;
        if (const auto v = sfo.get_str("APP_VER")) info.app_ver = *v;
        if (const auto v = sfo.get_str("PS3_SYSTEM_VER")) info.firmware = *v;
        if (const auto v = sfo.get_str("CATEGORY")) info.category = *v;
        if (const auto v = sfo.get_u32("PARENTAL_LEVEL")) info.parental_level = *v;
        if (const auto v = sfo.get_u32("RESOLUTION")) info.resolution = decode_resolution(*v);
        if (const auto v = sfo.get_u32("SOUND_FORMAT")) info.sound_format = decode_sound_format(*v);
      } catch (const Error&) {
      }
    }
  }
  if (info.title_id) info.region = ps3_region_from_title_id(*info.title_id);
  {
    const Ps3Region* encrypted = nullptr;
    for (const auto& region : table.regions) {
      if (!region.plain) { encrypted = &region; break; }
    }
    if (!encrypted) {
      info.encrypted = false;
    } else {
      std::ifstream probe_in(path, std::ios::binary);
      std::array<uint8_t, kPs3SectorSize> probe{};
      probe_in.seekg(static_cast<std::streamoff>(encrypted->start) * kPs3SectorSize, std::ios::beg);
      probe_in.read(reinterpret_cast<char*>(probe.data()), probe.size());
      if (probe_in) info.encrypted = looks_like_ciphertext(probe.data());
    }
  }

  return info;
}

void ps3_decrypt_file(const fs::path& input, const fs::path& output,
                      const std::optional<std::string>& key, bool force, Progress& progress) {
  if (!key) fail("a PS3 disc key is required; pass --key <hex|file>");
  process_file(input, output, load_key_candidates(*key), true, force, progress);
}

void ps3_encrypt_file(const fs::path& input, const fs::path& output,
                      const std::optional<std::string>& key, bool force, Progress& progress) {
  if (!key) fail("a PS3 disc key is required; pass --key <hex|file>");
  process_file(input, output, load_key_candidates(*key), false, force, progress);
}

}  // namespace pstools
