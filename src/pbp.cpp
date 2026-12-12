#include "pstools/pbp.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

extern "C" {
#include "miniz.h"
}

#include "pstools/iso9660.h"
#include "pstools/sfo.h"
#include "resources_psx.h"

namespace pstools {

namespace {
constexpr size_t kPbpHeaderLen = 40;
constexpr uint32_t kPbpVersion = 0x00010000;
constexpr size_t kBlockSize = 0x9300;
constexpr size_t kStoredHeaderLen = 5;
constexpr uint8_t kStoredHeader[kStoredHeaderLen] = {0x01, 0x00, 0x93, 0xFF, 0x6C};
constexpr size_t kDiscDataStart = 0x100000;
constexpr size_t kPsarAlign = 0x10000;
constexpr size_t kStartdatHeaderLen = 0x50;
constexpr uint32_t kLeadInFrames = 150;
constexpr uint32_t kMaxSectors = 449849;

const char* kSegmentNames[kPbpSegmentCount] = {
    "PARAM.SFO", "ICON0.PNG", "ICON1.PMF", "PIC0.PNG",
    "PIC1.PNG", "SND0.AT3", "DATA.PSP", "DATA.PSAR"};

struct CueFile {
  std::string name;
  fs::path path;
  uint64_t size = 0;
};

struct CueTrack {
  int number = 0;
  bool audio = false;
  std::string mode;
  size_t file_index = 0;
  uint32_t index01 = 0;
};

struct CueSheet {
  std::vector<CueFile> files;
  std::vector<CueTrack> tracks;
};

struct DiscTrack {
  int number = 0;
  bool audio = false;
  uint32_t start = 0;
};

struct DiscImage {
  std::vector<CueFile> files;
  std::vector<DiscTrack> tracks;
  std::string source;
  uint64_t image_size = 0;
  uint64_t sectors = 0;
};

uint32_t msf_to_frames(const std::string& text) {
  int m = 0, s = 0, f = 0;
  if (std::sscanf(text.c_str(), "%d:%d:%d", &m, &s, &f) != 3) fail("bad MSF time " + text);
  return static_cast<uint32_t>(m * 60 * 75 + s * 75 + f);
}

std::string trim(std::string text) {
  const auto begin = text.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) return "";
  const auto end = text.find_last_not_of(" \t\r\n");
  return text.substr(begin, end - begin + 1);
}

std::vector<std::string> split_words(const std::string& line) {
  std::vector<std::string> words;
  std::string current;
  bool quoted = false;
  for (char c : line) {
    if (c == '"') {
      quoted = !quoted;
      continue;
    }
    if (!quoted && (c == ' ' || c == '\t')) {
      if (!current.empty()) {
        words.push_back(current);
        current.clear();
      }
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) words.push_back(current);
  return words;
}

CueSheet parse_cue(const fs::path& path) {
  std::ifstream in(path);
  if (!in) fail("cannot open " + path.string());
  CueSheet sheet;
  std::string line;
  CueTrack* current = nullptr;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == ';' || line.rfind("REM", 0) == 0) continue;
    const auto words = split_words(line);
    if (words.empty()) continue;
    const std::string& cmd = words[0];
    if (cmd == "FILE") {
      if (words.size() < 2) fail("CUE FILE without a name");
      CueFile file;
      file.name = words[1];
      file.path = path.parent_path() / file.name;
      file.size = path_size(file.path);
      sheet.files.push_back(file);
      current = nullptr;
    } else if (cmd == "TRACK") {
      if (words.size() < 3) fail("CUE TRACK without a mode");
      CueTrack track;
      track.number = std::stoi(words[1]);
      track.mode = words[2];
      track.audio = track.mode == "AUDIO";
      track.file_index = sheet.files.empty() ? 0 : sheet.files.size() - 1;
      sheet.tracks.push_back(track);
      current = &sheet.tracks.back();
    } else if (cmd == "INDEX") {
      if (!current || words.size() < 3) fail("CUE INDEX without a track");
      if (words[1] == "01") current->index01 = msf_to_frames(words[2]);
    } else if (cmd == "PREGAP" || cmd == "POSTGAP") {
      if (words.size() >= 2 && msf_to_frames(words[1]) > 0) {
        fail("CUE " + cmd + " silence is not stored in a BIN and cannot be converted");
      }
    }
  }
  return sheet;
}

std::string detect_bin_mode(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot open " + path.string());
  uint8_t header[16] = {};
  in.read(reinterpret_cast<char*>(header), sizeof(header));
  const uint8_t sync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
  if (std::memcmp(header, sync, 12) == 0 && (header[15] == 1 || header[15] == 2)) {
    return header[15] == 1 ? "MODE1/2352" : "MODE2/2352";
  }
  return "MODE2/2352";
}

CueSheet sheet_for_bin(const fs::path& path) {
  CueSheet sheet;
  CueFile file;
  file.name = path.filename().string();
  file.path = path;
  file.size = path_size(path);
  sheet.files.push_back(file);
  CueTrack track;
  track.number = 1;
  track.mode = detect_bin_mode(path);
  track.audio = false;
  track.file_index = 0;
  track.index01 = 0;
  sheet.tracks.push_back(track);
  return sheet;
}

DiscImage build_disc(const CueSheet& sheet, const fs::path& source) {
  if (sheet.tracks.empty()) fail("CUE has no tracks");
  if (sheet.tracks.size() > 99) fail("CUE has more than 99 tracks");
  if (sheet.files.empty()) fail("CUE has no files");

  DiscImage disc;
  disc.source = source.string();
  disc.files = sheet.files;
  uint64_t total_sectors = 0;
  std::vector<uint64_t> file_starts;
  for (const auto& file : sheet.files) {
    if (file.size == 0 || file.size % 2352 != 0) fail("BIN is not a whole number of 2352-byte sectors: " + file.name);
    file_starts.push_back(total_sectors);
    total_sectors += file.size / 2352;
  }
  if (total_sectors > kMaxSectors) fail("disc is longer than 99:59:74");
  disc.sectors = total_sectors;
  disc.image_size = total_sectors * 2352;

  int expected = 1;
  uint32_t last_start = 0;
  for (const auto& track : sheet.tracks) {
    if (track.number != expected++) fail("CUE tracks are not numbered consecutively");
    if (track.mode != "AUDIO" && track.mode != "MODE1/2352" && track.mode != "MODE2/2352") {
      fail("unsupported CUE track mode " + track.mode);
    }
    if (track.file_index >= file_starts.size()) fail("CUE track has no FILE");
    const uint64_t start = file_starts[track.file_index] + track.index01;
    if (start > UINT32_MAX) fail("CUE track starts past the addressable range");
    if (start <= last_start && !disc.tracks.empty()) fail("CUE tracks are not in increasing order");
    disc.tracks.push_back({track.number, track.audio, static_cast<uint32_t>(start)});
    last_start = static_cast<uint32_t>(start);
  }
  if (disc.tracks.empty() || disc.tracks.front().audio) fail("the first track must be a data track");
  if (disc.tracks.front().start != 0) fail("the first data track must start at sector 0");
  return disc;
}

std::optional<std::string> normalize_title_id(const std::string& boot) {
  std::string base = boot;
  const auto slash = base.find_last_of("\\/:");
  if (slash != std::string::npos) base = base.substr(slash + 1);
  const auto semi = base.find(';');
  if (semi != std::string::npos) base.resize(semi);
  const auto underscore = base.find('_');
  if (underscore == std::string::npos) return std::nullopt;
  const std::string prefix = base.substr(0, underscore);
  const std::string rest = base.substr(underscore + 1);
  const auto dot = rest.find('.');
  if (dot == std::string::npos) return std::nullopt;
  const std::string high = rest.substr(0, dot);
  const std::string low = rest.substr(dot + 1);
  if (prefix.size() != 4 || high.size() != 3 || low.size() != 2) return std::nullopt;
  for (char c : prefix) if (!std::isalpha(static_cast<unsigned char>(c))) return std::nullopt;
  for (char c : high + low) if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
  return prefix + "-" + high + low;
}

std::optional<std::string> cnf_value(const std::string& text, const std::string& key) {
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    if (trim(line.substr(0, eq)) != key) continue;
    std::string value = trim(line.substr(eq + 1));
    const auto nul = value.find('\0');
    if (nul != std::string::npos) value.resize(nul);
    if (!value.empty()) return value;
  }
  return std::nullopt;
}

std::optional<std::string> read_disc_id_from_cue(const CueSheet& sheet) {
  if (sheet.files.empty() || sheet.tracks.empty()) return std::nullopt;
  const CueTrack& first = sheet.tracks.front();
  const size_t data_offset = first.mode == "MODE1/2352" ? 16 : 24;
  const IsoImage iso = IsoImage::open(sheet.files.front().path, 2352, data_offset);
  if (!iso.valid()) return std::nullopt;
  const auto cnf = iso.read_file("SYSTEM.CNF");
  if (!cnf) return std::nullopt;
  const std::string text(reinterpret_cast<const char*>(cnf->data()), cnf->size());
  const auto boot = cnf_value(text, "BOOT2").value_or(cnf_value(text, "BOOT").value_or(""));
  if (boot.empty()) return std::nullopt;
  return normalize_title_id(boot);
}

std::string image_disc_id(const std::string& normalized) {
  std::string id = normalized;
  id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
  return "_" + id.substr(0, 4) + "_" + id.substr(4);
}

std::string sfo_disc_id(const std::string& normalized) {
  std::string id = normalized;
  id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
  return id;
}

uint8_t bcd(uint32_t value) { return static_cast<uint8_t>(((value / 10 % 10) << 4) | (value % 10)); }

std::array<uint8_t, 3> msf_bcd(uint32_t frames) {
  const uint32_t m = frames / (60 * 75);
  const uint32_t s = (frames / 75) % 60;
  const uint32_t f = frames % 75;
  return {bcd(m), bcd(s), bcd(f)};
}

std::vector<uint8_t> build_toc(const DiscImage& disc) {
  std::vector<uint8_t> toc;
  auto entry = [](uint8_t control, uint8_t point, std::array<uint8_t, 3> p) {
    return std::array<uint8_t, 10>{control, 0, point, 0, 0, 0, 0, p[0], p[1], p[2]};
  };
  auto append = [&](const std::array<uint8_t, 10>& e) { toc.insert(toc.end(), e.begin(), e.end()); };
  const uint8_t data_control = 0x41;
  const uint8_t audio_control = 0x01;
  append(entry(data_control, 0xA0, {bcd(1), 0x20, 0}));
  const auto last = disc.tracks.back();
  const uint8_t last_control = last.audio ? audio_control : data_control;
  append(entry(last_control, 0xA1, {bcd(static_cast<uint32_t>(last.number)), 0, 0}));
  append(entry(last_control, 0xA2, msf_bcd(static_cast<uint32_t>(disc.sectors) + kLeadInFrames)));
  for (const auto& track : disc.tracks) {
    append(entry(track.audio ? audio_control : data_control,
                 bcd(static_cast<uint32_t>(track.number)),
                 msf_bcd(track.start + kLeadInFrames)));
  }
  return toc;
}

uint8_t bcd_decode(uint8_t value) { return static_cast<uint8_t>((value >> 4) * 10 + (value & 0x0F)); }

uint32_t bcd_msf_to_frames(uint8_t m, uint8_t s, uint8_t f) {
  return static_cast<uint32_t>(bcd_decode(m) * 60 * 75 + bcd_decode(s) * 75 + bcd_decode(f));
}

}  // namespace

std::optional<Bytes> read_span(std::ifstream& in, uint64_t offset, uint64_t size, uint64_t file_size) {
  if (size == 0 || offset > file_size || size > file_size - offset) return std::nullopt;
  Bytes data(static_cast<size_t>(size));
  in.clear();
  in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!in) return std::nullopt;
  return data;
}

Pbp Pbp::parse(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot open " + path.string());
  in.seekg(0, std::ios::end);
  const uint64_t size = static_cast<uint64_t>(in.tellg());
  if (size < kPbpHeaderLen) fail("not a PBP: file is shorter than its header");
  in.seekg(0, std::ios::beg);
  std::array<uint8_t, kPbpHeaderLen> header{};
  in.read(reinterpret_cast<char*>(header.data()), header.size());
  if (!in) fail("cannot read PBP header");
  if (std::memcmp(header.data(), "\0PBP", 4) != 0) fail("not a PBP: missing \\0PBP magic");

  Pbp pbp;
  pbp.file_size = size;
  pbp.version = le32(header.data() + 4);
  std::array<uint64_t, kPbpSegmentCount> offsets{};
  for (size_t i = 0; i < kPbpSegmentCount; ++i) offsets[i] = le32(header.data() + 8 + i * 4);
  if (offsets[0] < kPbpHeaderLen) fail("PBP segment 0 starts inside the header");
  for (size_t i = 0; i < kPbpSegmentCount; ++i) {
    const uint64_t end = i + 1 < kPbpSegmentCount ? offsets[i + 1] : size;
    if (end < offsets[i]) fail("PBP segment offsets are not monotonic");
    pbp.segments[i] = {offsets[i], end - offsets[i]};
  }
  return pbp;
}

PbpInfo read_pbp_info(const fs::path& path) {
  const Pbp pbp = Pbp::parse(path);
  PbpInfo info;
  info.version = pbp.version;
  info.file_size = pbp.file_size;
  for (size_t i = 0; i < kPbpSegmentCount; ++i) info.segment_sizes[i] = pbp.segments[i].size;

  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot open " + path.string());
  if (pbp.segments[0].size > 0) {
    Bytes sfo_bytes(static_cast<size_t>(pbp.segments[0].size));
    in.seekg(static_cast<std::streamoff>(pbp.segments[0].offset), std::ios::beg);
    in.read(reinterpret_cast<char*>(sfo_bytes.data()), static_cast<std::streamsize>(sfo_bytes.size()));
    try {
      const Sfo sfo = Sfo::parse(sfo_bytes);
      if (const auto v = sfo.get_str("TITLE")) info.title = *v;
      if (const auto v = sfo.get_str("DISC_ID")) info.disc_id = *v;
      if (const auto v = sfo.get_str("CATEGORY")) info.category = *v;
      if (const auto v = sfo.get_str("DISC_VERSION")) info.version_text = *v;
    } catch (const Error&) {
    }
  }
  if (pbp.segments[7].size >= 16) {
    std::array<uint8_t, 16> magic{};
    in.seekg(static_cast<std::streamoff>(pbp.segments[7].offset), std::ios::beg);
    in.read(reinterpret_cast<char*>(magic.data()), magic.size());
    if (std::memcmp(magic.data(), "PSISOIMG0000", 12) == 0) {
      info.psar_magic = "PSISOIMG0000";
    } else if (std::memcmp(magic.data(), "PSTITLEIMG000000", 16) == 0) {
      info.psar_magic = "PSTITLEIMG000000";
    } else {
      info.psar_magic = cstr(magic.data(), magic.size());
    }
  }
  return info;
}

void ps1_to_pbp(const fs::path& input, const fs::path& output, const Ps1PbpOptions& options,
                bool force, Progress& progress) {
  if (!force && fs::exists(output)) fail(output.string() + " already exists (use --force)");
  const bool is_cue = ends_with_ci(input.string(), ".cue");
  const CueSheet sheet = is_cue ? parse_cue(input) : sheet_for_bin(input);
  const DiscImage disc = build_disc(sheet, input);
  const auto detected_id = read_disc_id_from_cue(sheet);
  const std::string disc_id = options.disc_id.value_or(detected_id.value_or(""));
  if (disc_id.empty()) fail("could not read a PS1 disc ID from SYSTEM.CNF; pass --disc-id SLUS-99999");
  const std::string normalized = disc_id.find('-') != std::string::npos ? disc_id : (disc_id.size() == 9 ? disc_id.substr(0, 4) + "-" + disc_id.substr(4) : disc_id);
  if (normalized.size() != 10 || normalized[4] != '-') fail("disc ID must look like SLUS-99999");
  const std::string title = options.title.value_or(basename_no_ext(input));

  const Bytes sfo = write_sfo({
      {"BOOTABLE", false, "", 1, 4},
      {"CATEGORY", true, "ME", 0, 4},
      {"DISC_ID", true, sfo_disc_id(normalized), 0, 16},
      {"DISC_VERSION", true, "1.00", 0, 8},
      {"LICENSE", true, "pstools", 0, 512},
      {"PARENTAL_LEVEL", false, "", 3, 4},
      {"PSP_SYSTEM_VER", true, "3.01", 0, 8},
      {"REGION", false, "", 0x8000, 4},
      {"TITLE", true, title, 0, 128},
  });
  const Bytes icon0 = options.icon0 ? read_file(*options.icon0) : Bytes{};
  const Bytes pic1 = options.pic1 ? read_file(*options.pic1) : Bytes{};
  const Bytes splash = options.splash ? read_file(*options.splash) : Bytes(kStartdatPng, kStartdatPng + kStartdatPngSize);
  const Bytes data_psp(kDataPsp, kDataPsp + kDataPspSize);

  const uint64_t blocks = (disc.image_size + kBlockSize - 1) / kBlockSize;
  const uint64_t stored_len = blocks * (kBlockSize + kStoredHeaderLen);
  const uint64_t startdat_len = kStartdatHeaderLen + splash.size();
  const uint64_t psar_size = kDiscDataStart + stored_len + startdat_len;
  const uint64_t sizes[7] = {sfo.size(), icon0.size(), 0, 0, pic1.size(), 0, data_psp.size()};
  std::array<uint64_t, kPbpSegmentCount> offsets{};
  uint64_t next = kPbpHeaderLen;
  for (size_t i = 0; i < 7; ++i) {
    offsets[i] = next;
    next += sizes[i];
  }
  offsets[7] = (next + kPsarAlign - 1) / kPsarAlign * kPsarAlign;
  if (offsets[7] + psar_size > UINT32_MAX) fail("EBOOT.PBP would exceed the 4 GiB FAT32 limit");

  ensure_parent(output);
  std::ofstream out(output, std::ios::binary | std::ios::trunc);
  if (!out) fail("cannot create " + output.string());
  std::array<uint8_t, kPbpHeaderLen> header{};
  std::memcpy(header.data(), "\0PBP", 4);
  put_le32(header.data() + 4, kPbpVersion);
  for (size_t i = 0; i < kPbpSegmentCount; ++i) put_le32(header.data() + 8 + i * 4, static_cast<uint32_t>(offsets[i]));
  out.write(reinterpret_cast<const char*>(header.data()), header.size());
  out.write(reinterpret_cast<const char*>(sfo.data()), static_cast<std::streamsize>(sfo.size()));
  if (!icon0.empty()) out.write(reinterpret_cast<const char*>(icon0.data()), static_cast<std::streamsize>(icon0.size()));
  if (!pic1.empty()) out.write(reinterpret_cast<const char*>(pic1.data()), static_cast<std::streamsize>(pic1.size()));
  out.write(reinterpret_cast<const char*>(data_psp.data()), static_cast<std::streamsize>(data_psp.size()));
  std::vector<char> pad(static_cast<size_t>(offsets[7] - static_cast<uint64_t>(out.tellp())), 0);
  if (!pad.empty()) out.write(pad.data(), static_cast<std::streamsize>(pad.size()));

  const uint64_t end = (kDiscDataStart + stored_len + 15) & ~uint64_t(15);
  const uint64_t after_startdat = end + startdat_len;
  Bytes psiso(kDiscDataStart, 0);
  std::memcpy(psiso.data(), "PSISOIMG0000", 12);
  put_le32(psiso.data() + 0x0C, static_cast<uint32_t>(end));
  const std::string image_id = image_disc_id(normalized);
  std::memcpy(psiso.data() + 0x400, image_id.data(), std::min<size_t>(image_id.size(), 0x20));
  const auto toc = build_toc(disc);
  if (toc.size() > 0x3FC) fail("TOC is too large for the PSISOIMG header");
  std::memcpy(psiso.data() + 0x800, toc.data(), toc.size());
  put_le32(psiso.data() + 0xBFC, static_cast<uint32_t>(kDiscDataStart));
  put_le32(psiso.data() + 0x1220, static_cast<uint32_t>(after_startdat));
  psiso[0x1228] = 0xFF;
  psiso[0x1229] = 0x07;
  std::memcpy(psiso.data() + 0x122C, title.data(), std::min<size_t>(title.size(), 0x7F));
  for (uint64_t i = 0; i < blocks; ++i) {
    put_le32(psiso.data() + 0x4000 + i * 32, static_cast<uint32_t>(i * (kBlockSize + kStoredHeaderLen)));
    const uint16_t block_len = static_cast<uint16_t>(kBlockSize + kStoredHeaderLen);
    psiso[0x4000 + i * 32 + 4] = static_cast<uint8_t>(block_len);
    psiso[0x4000 + i * 32 + 5] = static_cast<uint8_t>(block_len >> 8);
  }
  out.write(reinterpret_cast<const char*>(psiso.data()), static_cast<std::streamsize>(psiso.size()));

  progress.start(disc.image_size, "Building EBOOT.PBP");
  uint64_t done = 0;
  for (const auto& file : disc.files) {
    std::ifstream in(file.path, std::ios::binary);
    if (!in) fail("cannot open " + file.path.string());
    uint64_t remaining = file.size;
    while (remaining > 0) {
      Bytes block(kBlockSize, 0);
      const size_t take = static_cast<size_t>(std::min<uint64_t>(remaining, kBlockSize));
      in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(take));
      if (!in) fail("short read from " + file.path.string());
      out.write(reinterpret_cast<const char*>(kStoredHeader), kStoredHeaderLen);
      out.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(block.size()));
      remaining -= take;
      done += take;
      progress.update(done);
    }
  }
  std::array<uint8_t, kStartdatHeaderLen> startdat{};
  std::memcpy(startdat.data(), "STARTDAT", 8);
  put_le32(startdat.data() + 0x08, 1);
  put_le32(startdat.data() + 0x0C, 1);
  put_le32(startdat.data() + 0x10, kStartdatHeaderLen);
  put_le32(startdat.data() + 0x14, static_cast<uint32_t>(splash.size()));
  out.write(reinterpret_cast<const char*>(startdat.data()), startdat.size());
  out.write(reinterpret_cast<const char*>(splash.data()), static_cast<std::streamsize>(splash.size()));
  progress.finish();
}

void pbp_extract(const fs::path& input, const fs::path& output_dir, bool force, Progress& progress) {
  const Pbp pbp = Pbp::parse(input);
  if (!force && fs::exists(output_dir)) {
    std::error_code ec;
    if (!fs::is_empty(output_dir, ec)) fail(output_dir.string() + " already exists (use --force)");
  }
  std::error_code ec;
  fs::create_directories(output_dir, ec);
  if (ec) fail("cannot create " + output_dir.string() + ": " + ec.message());

  std::ifstream in(input, std::ios::binary);
  if (!in) fail("cannot open " + input.string());
  progress.start(pbp.file_size, "Extracting PBP");
  for (size_t i = 0; i < kPbpSegmentCount; ++i) {
    if (pbp.segments[i].size == 0) continue;
    const auto data = read_span(in, pbp.segments[i].offset, pbp.segments[i].size, pbp.file_size);
    if (data) write_file(output_dir / kSegmentNames[i], *data);
    progress.update(pbp.segments[i].offset + pbp.segments[i].size);
  }

  if (pbp.segments[7].size >= 12) {
    const auto psar = read_span(in, pbp.segments[7].offset, pbp.segments[7].size, pbp.file_size);
    if (psar && psar->size() >= 0xC00 && std::memcmp(psar->data(), "PSISOIMG0000", 12) == 0) {
      const uint8_t* h = psar->data();
      std::vector<uint8_t> toc(h + 0x800, h + 0x800 + 0x3FC);
      struct ExtractedTrack { int number; bool audio; uint32_t start; };
      std::vector<ExtractedTrack> tracks;
      uint32_t lead_out = 0;
      for (size_t off = 0; off + 10 <= toc.size(); off += 10) {
        const uint8_t point = toc[off + 2];
        if (point == 0) break;
        if (point == 0xA0 || point == 0xA1) continue;
        const uint32_t frames = bcd_msf_to_frames(toc[off + 7], toc[off + 8], toc[off + 9]);
        if (point == 0xA2) { lead_out = frames > kLeadInFrames ? frames - kLeadInFrames : 0; continue; }
        if (frames < kLeadInFrames) continue;
        const bool audio = (toc[off] >> 4) == 0;
        tracks.push_back({point, audio, frames - kLeadInFrames});
      }
      uint64_t expected = lead_out > 0 ? static_cast<uint64_t>(lead_out) * 2352 : 0;
      if (expected == 0) expected = psar->size() > kDiscDataStart ? psar->size() - kDiscDataStart : 0;
      Bytes disc;
      for (size_t i = 0; i < 32256; ++i) {
        const size_t at = 0x4000 + i * 32;
        if (at + 6 > psar->size()) break;
        const uint32_t offset = le32(h + at);
        const uint16_t size = le16(h + at + 4);
        if (size == 0) break;
        const uint64_t block_at = static_cast<uint64_t>(kDiscDataStart) + offset;
        if (block_at + size > psar->size()) break;
        std::array<uint8_t, kBlockSize> block{};
        const size_t out_len = tinfl_decompress_mem_to_mem(block.data(), block.size(), h + block_at, size, 0);
        if (out_len == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) fail("cannot inflate a PSISOIMG block");
        disc.insert(disc.end(), block.begin(), block.begin() + out_len);
        if (expected > 0 && disc.size() >= expected) break;
      }
      if (expected > 0 && disc.size() > expected) disc.resize(static_cast<size_t>(expected));
      write_file(output_dir / "disc.bin", disc);
      if (tracks.empty()) tracks.push_back({1, false, 0});
      std::ostringstream cue;
      cue << "FILE \"disc.bin\" BINARY\n";
      for (size_t i = 0; i < tracks.size(); ++i) {
        cue << "  TRACK " << std::setw(2) << std::setfill('0') << (i + 1) << (tracks[i].audio ? " AUDIO\n" : " MODE2/2352\n");
        const uint32_t start = tracks[i].start;
        char msf[32];
        std::snprintf(msf, sizeof(msf), "%02u:%02u:%02u", start / (60 * 75), (start / 75) % 60, start % 75);
        cue << "    INDEX 01 " << msf << "\n";
      }
      const std::string cue_text = cue.str();
      write_file(output_dir / "disc.cue", Bytes(cue_text.begin(), cue_text.end()));
    }
  }
  progress.finish();
}

}  // namespace pstools
