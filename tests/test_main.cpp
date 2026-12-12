#include <catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "pstools/common.h"
#include "pstools/crypto.h"
#include "pstools/pbp.h"
#include "pstools/pkg.h"
#include "pstools/ps3.h"
#include "pstools/sfo.h"

namespace fs = std::filesystem;
using namespace pstools;

namespace {

fs::path temp_dir(const std::string& name) {
  const fs::path dir = fs::temp_directory_path() / ("pstools-test-" + name + "-" + std::to_string(std::rand()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  return dir;
}

Bytes read_bytes(const fs::path& path) { return read_file(path); }

void both_endian_u32(Bytes& buf, size_t off, uint32_t value) {
  put_le32(buf.data() + off, value);
  put_be32(buf.data() + off + 4, value);
}

void dir_record(Bytes& out, const std::vector<uint8_t>& name, uint32_t lba, uint32_t size, bool is_dir) {
  const size_t len = (33 + name.size() + 1) & ~size_t(1);
  Bytes rec(len, 0);
  rec[0] = static_cast<uint8_t>(len);
  both_endian_u32(rec, 2, lba);
  both_endian_u32(rec, 10, size);
  rec[25] = is_dir ? 0x02 : 0x00;
  rec[32] = static_cast<uint8_t>(name.size());
  std::memcpy(rec.data() + 33, name.data(), name.size());
  out.insert(out.end(), rec.begin(), rec.end());
}

std::vector<uint8_t> name_bytes(const std::string& name) {
  return std::vector<uint8_t>(name.begin(), name.end());
}

Bytes make_ps3_iso() {
  constexpr uint32_t kSectors = 24;
  Bytes iso(kSectors * 2048, 0);
  // One plain region covering the image.
  put_be32(iso.data(), 1);
  put_be32(iso.data() + 0x0C, kSectors - 1);

  Bytes pvd(2048, 0);
  pvd[0] = 1;
  std::memcpy(pvd.data() + 1, "CD001", 5);
  pvd[156] = 34;
  both_endian_u32(pvd, 158, 17);
  both_endian_u32(pvd, 166, 2048);
  pvd[181] = 0x02;
  pvd[188] = 1;
  std::memcpy(iso.data() + 16 * 2048, pvd.data(), pvd.size());

  Bytes root;
  dir_record(root, {0}, 17, 2048, true);
  dir_record(root, {1}, 17, 2048, true);
  dir_record(root, name_bytes("PS3_DISC.SFB;1"), 18, 32, false);
  dir_record(root, name_bytes("PS3_GAME"), 19, 2048, true);
  std::memcpy(iso.data() + 17 * 2048, root.data(), root.size());

  Bytes sfb(32, 0);
  std::memcpy(sfb.data(), ".SFB", 4);
  std::memcpy(iso.data() + 18 * 2048, sfb.data(), sfb.size());

  const Bytes sfo = write_sfo({
      {"TITLE", true, "Synthetic PS3", 0, 64},
      {"TITLE_ID", true, "BLUS30000", 0, 16},
      {"CATEGORY", true, "DG", 0, 4},
      {"VERSION", true, "01.00", 0, 8},
      {"APP_VER", true, "01.01", 0, 8},
      {"PARENTAL_LEVEL", false, "", 5, 4},
  });

  Bytes game;
  dir_record(game, {0}, 19, 2048, true);
  dir_record(game, {1}, 17, 2048, true);
  dir_record(game, name_bytes("PARAM.SFO;1"), 20, static_cast<uint32_t>(sfo.size()), false);
  std::memcpy(iso.data() + 19 * 2048, game.data(), game.size());
  std::memcpy(iso.data() + 20 * 2048, sfo.data(), std::min<size_t>(sfo.size(), 2048));
  return iso;
}

Bytes make_ps1_bin() {
  constexpr uint32_t kSectors = 20;
  Bytes bin(kSectors * 2352, 0);
  auto at = [&](uint32_t lba) { return bin.data() + lba * 2352 + 24; };

  Bytes pvd(2048, 0);
  pvd[0] = 1;
  std::memcpy(pvd.data() + 1, "CD001", 5);
  pvd[156] = 34;
  both_endian_u32(pvd, 158, 17);
  both_endian_u32(pvd, 166, 2048);
  pvd[181] = 0x02;
  pvd[188] = 1;
  std::memcpy(at(16), pvd.data(), pvd.size());

  Bytes root;
  dir_record(root, {0}, 17, 2048, true);
  dir_record(root, {1}, 17, 2048, true);
  dir_record(root, name_bytes("SYSTEM.CNF;1"), 18, 64, false);
  std::memcpy(at(17), root.data(), root.size());

  const std::string cnf = "BOOT = cdrom:\\SLUS_999.99;1\r\nVER = 1.00\r\n";
  std::memcpy(at(18), cnf.data(), cnf.size());
  return bin;
}

Bytes make_cnt() {
  const Bytes sfo = write_sfo({
      {"TITLE", true, "Synthetic PS4", 0, 64},
      {"TITLE_ID", true, "CUSA00001", 0, 16},
      {"CATEGORY", true, "gd", 0, 4},
      {"APP_VER", true, "01.02", 0, 8},
      {"VERSION", true, "01.00", 0, 8},
      {"SYSTEM_VER", false, "", 0x05050000, 4},
      {"APP_TYPE", false, "", 1, 4},
      {"PARENTAL_LEVEL", false, "", 5, 4},
  });
  const Bytes icon = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0};

  struct Item { uint32_t id; std::string name; Bytes data; };
  std::vector<Item> items = {
      {0x0200, "", {}},
      {0x1000, "param.sfo", sfo},
      {0x1200, "icon0.png", icon},
  };
  Bytes names = {0};
  std::vector<uint32_t> name_offsets;
  for (auto& item : items) {
    if (item.name.empty()) {
      name_offsets.push_back(0);
    } else {
      name_offsets.push_back(static_cast<uint32_t>(names.size()));
      names.insert(names.end(), item.name.begin(), item.name.end());
      names.push_back(0);
    }
  }
  items[0].data = names;

  const uint64_t table_offset = 0x1000;
  const uint64_t payload_base = table_offset + items.size() * 0x20;
  uint64_t cursor = payload_base;
  Bytes out(payload_base, 0);
  const unsigned char cnt_magic[4] = {0x7F, 'C', 'N', 'T'};
  std::memcpy(out.data(), cnt_magic, 4);
  put_be32(out.data() + 4, 0x80000001u);
  put_be32(out.data() + 0x10, static_cast<uint32_t>(items.size()));
  put_be32(out.data() + 0x18, static_cast<uint32_t>(table_offset));
  const std::string content_id = "UP9000-CUSA00001_00-SYNTHETICPS4000";
  std::memcpy(out.data() + 0x40, content_id.data(), content_id.size());
  put_be32(out.data() + 0x70, 0xF);
  put_be32(out.data() + 0x74, 0x1A);
  put_be32(out.data() + 0x78, 0x04020000);
  put_be32(out.data() + 0x80, 0x20230115);
  put_le64(out.data() + 0x410, 0x8000);
  put_le64(out.data() + 0x418, 0x4000);
  put_le64(out.data() + 0x430, 0);

  for (size_t i = 0; i < items.size(); ++i) {
    const uint64_t rec = table_offset + i * 0x20;
    put_be32(out.data() + rec, items[i].id);
    put_be32(out.data() + rec + 4, name_offsets[i]);
    put_be32(out.data() + rec + 0x10, static_cast<uint32_t>(cursor));
    put_be32(out.data() + rec + 0x14, static_cast<uint32_t>(items[i].data.size()));
    out.insert(out.end(), items[i].data.begin(), items[i].data.end());
    cursor += items[i].data.size();
  }
  return out;
}

Bytes make_ps5_cnt() {
  const std::string json = R"({
    "applicationCategoryType": 0,
    "applicationDrmType": "standard",
    "contentId": "UP9000-PPSA00001_00-SYNTHETICPS5000",
    "contentVersion": "01.000.000",
    "localizedParameters": {
      "defaultLanguage": "ja-JP",
      "en-US": { "titleName": "Synthetic PS5" },
      "ja-JP": { "titleName": "Gousei PS5" }
    },
    "masterVersion": "01.00",
    "pubtools": { "creationDate": "2023-01-15 09:41:00" },
    "requiredSystemSoftwareVersion": "0x0114000000000000",
    "sdkVersion": "0x0400000000000000",
    "targetContentVersion": "01.001.000",
    "titleId": "PPSA00001"
  })";
  const Bytes json_bytes(json.begin(), json.end());
  const Bytes icon = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0};
  struct Item { uint32_t id; std::string name; Bytes data; };
  std::vector<Item> items = {
      {0x0200, "", {}},
      {0x2000, "param.json", json_bytes},
      {0x1200, "icon0.png", icon},
  };
  Bytes names = {0};
  std::vector<uint32_t> name_offsets;
  for (auto& item : items) {
    if (item.name.empty()) {
      name_offsets.push_back(0);
    } else {
      name_offsets.push_back(static_cast<uint32_t>(names.size()));
      names.insert(names.end(), item.name.begin(), item.name.end());
      names.push_back(0);
    }
  }
  items[0].data = names;
  const uint64_t table_offset = 0x1000;
  const uint64_t payload_base = table_offset + items.size() * 0x20;
  uint64_t cursor = payload_base;
  Bytes out(payload_base, 0);
  const unsigned char cnt_magic[4] = {0x7F, 'C', 'N', 'T'};
  std::memcpy(out.data(), cnt_magic, 4);
  put_be32(out.data() + 4, 0x80000001u);
  put_be32(out.data() + 0x10, static_cast<uint32_t>(items.size()));
  put_be32(out.data() + 0x18, static_cast<uint32_t>(table_offset));
  const std::string content_id = "UP9000-PPSA00001_00-SYNTHETICPS5000";
  std::memcpy(out.data() + 0x40, content_id.data(), content_id.size());
  put_be32(out.data() + 0x70, 0xF);
  put_be32(out.data() + 0x74, 0x20);
  put_be32(out.data() + 0x80, 0x20230115);
  for (size_t i = 0; i < items.size(); ++i) {
    const uint64_t rec = table_offset + i * 0x20;
    put_be32(out.data() + rec, items[i].id);
    put_be32(out.data() + rec + 4, name_offsets[i]);
    put_be32(out.data() + rec + 0x10, static_cast<uint32_t>(cursor));
    put_be32(out.data() + rec + 0x14, static_cast<uint32_t>(items[i].data.size()));
    out.insert(out.end(), items[i].data.begin(), items[i].data.end());
    cursor += items[i].data.size();
  }
  return out;
}

}  // namespace

TEST_CASE("AES-128-CBC NIST vector") {
  const auto key = parse_key128("2b7e151628aed2a6abf7158809cf4f3c");
  const std::array<uint8_t, 16> iv = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                      0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
  std::array<uint8_t, 16> block = {0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
                                   0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a};
  Aes128Cbc aes(key);
  aes.encrypt(iv.data(), block.data(), block.size());
  const std::array<uint8_t, 16> expected = {0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
                                            0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d};
  REQUIRE(block == expected);
  aes.decrypt(iv.data(), block.data(), block.size());
  const std::array<uint8_t, 16> plain = {0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
                                         0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a};
  REQUIRE(block == plain);
}

TEST_CASE("PS3 region table parses alternating plain and encrypted runs") {
  Bytes sector0(2048, 0);
  put_be32(sector0.data(), 2);
  for (int i = 0; i < 3; ++i) put_be32(sector0.data() + 0x0C + i * 4, i == 0 ? 1 : 4);
  const auto table = parse_ps3_region_table(sector0);
  REQUIRE(table.total_sectors == 5);
  REQUIRE(table.regions.size() == 3);
  REQUIRE(table.regions[0].plain);
  REQUIRE(table.regions[0].start == 0);
  REQUIRE(table.regions[0].last == 1);
  REQUIRE(!table.regions[1].plain);
  REQUIRE(table.regions[1].start == 2);
  REQUIRE(table.regions[1].last == 3);
  REQUIRE(table.regions[2].plain);
  REQUIRE(table.regions[2].start == 4);
  REQUIRE(table.regions[2].last == 4);
}

TEST_CASE("PS3 decrypt and encrypt round-trip a synthetic disc") {
  const auto dir = temp_dir("ps3");
  const auto key = parse_key128("00112233445566778899aabbccddeeff");
  constexpr uint32_t kSectors = 5;
  Bytes plain(kSectors * 2048, 0);
  for (uint32_t lba = 0; lba < kSectors; ++lba) {
    // Real ISO sectors are mostly zero-padded; a high-entropy synthetic
    // sector would make the key probe indistinguishable from ciphertext.
    for (size_t i = 0; i < 64; ++i) plain[lba * 2048 + i] = static_cast<uint8_t>((lba * 37 + i) & 0xFF);
  }
  put_be32(plain.data(), 2);
  for (int i = 0; i < 3; ++i) put_be32(plain.data() + 0x0C + i * 4, i == 0 ? 1 : 4);
  Bytes encrypted = plain;
  Aes128Cbc aes(key);
  for (uint32_t lba = 2; lba <= 3; ++lba) {
    std::array<uint8_t, 16> iv{};
    iv[12] = static_cast<uint8_t>(lba >> 24);
    iv[13] = static_cast<uint8_t>(lba >> 16);
    iv[14] = static_cast<uint8_t>(lba >> 8);
    iv[15] = static_cast<uint8_t>(lba);
    aes.encrypt(iv.data(), encrypted.data() + lba * 2048, 2048);
  }
  const auto input = dir / "game.iso";
  write_file(input, encrypted);
  const auto decrypted = dir / "decrypted.iso";
  const auto reencrypted = dir / "reencrypted.iso";
  Progress progress(true);
  ps3_decrypt_file(input, decrypted, "00112233445566778899aabbccddeeff", true, progress);
  REQUIRE(read_bytes(decrypted) == plain);
  ps3_encrypt_file(decrypted, reencrypted, "00112233445566778899aabbccddeeff", true, progress);
  REQUIRE(read_bytes(reencrypted) == encrypted);
  const auto wrong = dir / "wrong.iso";
  REQUIRE_THROWS_AS(ps3_decrypt_file(input, wrong, "ffeeddccbbaa99887766554433221100", true, progress), Error);
}

TEST_CASE("PARAM.SFO writer and parser agree") {
  const Bytes blob = write_sfo({
      {"TITLE", true, "Game", 0, 32},
      {"TITLE_ID", true, "SLUS99999", 0, 16},
      {"PARENTAL_LEVEL", false, "", 5, 4},
  });
  const Sfo sfo = Sfo::parse(blob);
  REQUIRE(sfo.get_str("TITLE") == std::optional<std::string>("Game"));
  REQUIRE(sfo.get_str("TITLE_ID") == std::optional<std::string>("SLUS99999"));
  REQUIRE(sfo.get_u32("PARENTAL_LEVEL") == std::optional<uint32_t>(5));
}

TEST_CASE("PS3 info reads PS3_DISC.SFB and PARAM.SFO") {
  const auto dir = temp_dir("ps3info");
  const auto path = dir / "game.iso";
  write_file(path, make_ps3_iso());
  const auto info = read_ps3_info(path);
  REQUIRE(info.title == std::optional<std::string>("Synthetic PS3"));
  REQUIRE(info.title_id == std::optional<std::string>("BLUS30000"));
  REQUIRE(info.region == std::optional<std::string>("USA"));
  REQUIRE(info.category == std::optional<std::string>("DG"));
  REQUIRE(info.region_count == 1);
  REQUIRE(info.total_sectors == 24);
}

TEST_CASE("PKG info and extraction read a synthetic CNT") {
  const auto dir = temp_dir("pkg");
  const auto path = dir / "game.pkg";
  write_file(path, make_cnt());
  const auto info = read_pkg_info(path);
  REQUIRE(info.platform == PkgPlatform::Ps4);
  REQUIRE(info.content_id == "UP9000-CUSA00001_00-SYNTHETICPS4000");
  REQUIRE(info.title == std::optional<std::string>("Synthetic PS4"));
  REQUIRE(info.title_id == std::optional<std::string>("CUSA00001"));
  REQUIRE(info.category == std::optional<std::string>("gd"));
  REQUIRE(info.app_type == std::optional<uint32_t>(1));
  REQUIRE(info.entry_count == 3);

  const auto out = dir / "extracted";
  Progress progress(true);
  pkg_extract(path, out, true, progress);
  REQUIRE(fs::exists(out / "param.sfo"));
  REQUIRE(fs::exists(out / "icon0.png"));
  REQUIRE(fs::exists(out / "pkg.json"));
}

TEST_CASE("PS1 BIN/CUE to EBOOT.PBP round-trips the disc") {
  const auto dir = temp_dir("pbp");
  const auto bin_path = dir / "disc.bin";
  const auto cue_path = dir / "disc.cue";
  const auto pbp_path = dir / "EBOOT.PBP";
  const Bytes bin = make_ps1_bin();
  write_file(bin_path, bin);
  const std::string cue = "FILE \"disc.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n";
  write_file(cue_path, Bytes(cue.begin(), cue.end()));

  Ps1PbpOptions options;
  options.title = "Synthetic PS1";
  options.disc_id = "SLUS-99999";
  Progress progress(true);
  ps1_to_pbp(cue_path, pbp_path, options, true, progress);

  const auto info = read_pbp_info(pbp_path);
  REQUIRE(info.title == std::optional<std::string>("Synthetic PS1"));
  REQUIRE(info.disc_id == std::optional<std::string>("SLUS99999"));
  REQUIRE(info.category == std::optional<std::string>("ME"));
  REQUIRE(info.psar_magic == std::optional<std::string>("PSISOIMG0000"));

  const auto out = dir / "extracted";
  pbp_extract(pbp_path, out, true, progress);
  REQUIRE(read_bytes(out / "disc.bin") == bin);
  REQUIRE(fs::exists(out / "disc.cue"));
  REQUIRE(fs::exists(out / "PARAM.SFO"));
}

TEST_CASE("Malformed inputs fail without crashing") {
  REQUIRE_THROWS_AS(parse_ps3_region_table(Bytes(4, 0)), Error);
  Bytes bad_sfo = {'X', 'X', 'X', 'X'};
  REQUIRE_THROWS_AS(Sfo::parse(bad_sfo), Error);
  const auto dir = temp_dir("bad-pbp");
  const auto path = dir / "bad.pbp";
  write_file(path, Bytes(40, 0));
  REQUIRE_THROWS_AS(Pbp::parse(path), Error);
}

TEST_CASE("PS1 BIN-only input round-trips through EBOOT.PBP") {
  const auto dir = temp_dir("pbp-bin");
  const auto bin_path = dir / "disc.bin";
  const auto pbp_path = dir / "EBOOT.PBP";
  const Bytes bin = make_ps1_bin();
  write_file(bin_path, bin);
  Ps1PbpOptions options;
  options.title = "BIN Only";
  options.disc_id = "SLUS-99999";
  Progress progress(true);
  ps1_to_pbp(bin_path, pbp_path, options, true, progress);
  const auto out = dir / "out";
  pbp_extract(pbp_path, out, true, progress);
  REQUIRE(read_bytes(out / "disc.bin") == bin);
  REQUIRE(fs::exists(out / "disc.cue"));
}

TEST_CASE("Multi-track CUE preserves the whole raw disc") {
  const auto dir = temp_dir("pbp-multitrack");
  const auto bin_path = dir / "disc.bin";
  const auto cue_path = dir / "disc.cue";
  const auto pbp_path = dir / "EBOOT.PBP";
  const Bytes bin = make_ps1_bin();
  write_file(bin_path, bin);
  const std::string cue =
      "FILE \"disc.bin\" BINARY\n"
      "  TRACK 01 MODE2/2352\n"
      "    INDEX 01 00:00:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:00:10\n";
  write_file(cue_path, Bytes(cue.begin(), cue.end()));
  Ps1PbpOptions options;
  options.title = "Two Tracks";
  options.disc_id = "SLUS-99999";
  Progress progress(true);
  ps1_to_pbp(cue_path, pbp_path, options, true, progress);
  const auto out = dir / "out";
  pbp_extract(pbp_path, out, true, progress);
  REQUIRE(read_bytes(out / "disc.bin") == bin);
  const Bytes cue_bytes = read_bytes(out / "disc.cue");
  const std::string extracted_cue(cue_bytes.begin(), cue_bytes.end());
  REQUIRE(extracted_cue.find("TRACK 02 AUDIO") != std::string::npos);
}

TEST_CASE("PS5 param.json metadata is parsed") {
  const auto dir = temp_dir("ps5");
  const auto path = dir / "game.pkg";
  write_file(path, make_ps5_cnt());
  const auto info = read_pkg_info(path);
  REQUIRE(info.platform == PkgPlatform::Ps5);
  REQUIRE(info.content_id == "UP9000-PPSA00001_00-SYNTHETICPS5000");
  REQUIRE(info.title == std::optional<std::string>("Gousei PS5"));
  REQUIRE(info.title_id == std::optional<std::string>("PPSA00001"));
  REQUIRE(info.system_ver == std::optional<std::string>("01.14"));
  REQUIRE(info.sdk_version == std::optional<std::string>("04.00"));
  REQUIRE(info.application_drm_type == std::optional<std::string>("standard"));
  REQUIRE(info.content_kind == std::optional<std::string>("Update"));
}
