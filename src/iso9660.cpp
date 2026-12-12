#include "pstools/iso9660.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace pstools {

namespace {
constexpr uint32_t kPvdSector = 16;
constexpr uint32_t kMaxDirBytes = 1 << 20;
}  // namespace

IsoImage IsoImage::open(const fs::path& path, size_t sector_size, size_t data_offset) {
  IsoImage image;
  image.path_ = path;
  image.sector_size_ = sector_size;
  image.data_offset_ = data_offset;
  const uint64_t size = path_size(path);
  image.sectors_ = size / sector_size;
  if (image.sectors_ <= kPvdSector) return image;

  Bytes pvd;
  if (!image.read_sector(kPvdSector, pvd)) return image;
  if (std::memcmp(pvd.data() + 1, "CD001", 5) != 0) return image;
  image.root_ = record_fields(pvd.data() + 156, 34);
  if (!image.root_) return image;
  image.valid_ = true;
  image.volume_id_ = cstr(pvd.data() + 40, 32);
  return image;
}

bool IsoImage::read_sector(uint32_t lba, Bytes& out) const {
  if (lba >= sectors_) return false;
  std::ifstream in(path_, std::ios::binary);
  if (!in) return false;
  in.seekg(static_cast<std::streamoff>(lba) * static_cast<std::streamoff>(sector_size_) +
               static_cast<std::streamoff>(data_offset_),
           std::ios::beg);
  out.assign(2048, 0);
  in.read(reinterpret_cast<char*>(out.data()), 2048);
  return static_cast<bool>(in) || in.gcount() == 2048;
}

std::optional<IsoEntry> IsoImage::record_fields(const uint8_t* rec, size_t len) {
  if (len < 34) return std::nullopt;
  IsoEntry entry;
  entry.lba = le32(rec + 2);
  entry.size = le32(rec + 10);
  entry.is_dir = (rec[25] & 0x02) != 0;
  return entry;
}

std::optional<Bytes> IsoImage::read_extent(const IsoEntry& entry, uint32_t cap) const {
  if (entry.size > cap) return std::nullopt;
  Bytes out;
  out.reserve(entry.size);
  uint32_t remaining = entry.size;
  uint32_t lba = entry.lba;
  while (remaining > 0) {
    Bytes sector;
    if (!read_sector(lba, sector)) return std::nullopt;
    const uint32_t take = std::min<uint32_t>(remaining, 2048);
    out.insert(out.end(), sector.begin(), sector.begin() + take);
    remaining -= take;
    ++lba;
  }
  return out;
}

std::optional<IsoEntry> IsoImage::find_in_dir(const Bytes& dir, const std::string& name) const {
  size_t off = 0;
  while (off < dir.size()) {
    const uint8_t rec_len = dir[off];
    if (rec_len == 0) {
      off = (off / 2048 + 1) * 2048;
      continue;
    }
    if (rec_len < 34 || off + rec_len > dir.size()) break;
    const uint8_t* rec = dir.data() + off;
    const uint8_t name_len = rec[32];
    if (33 + name_len <= rec_len) {
      std::string raw(reinterpret_cast<const char*>(rec + 33), name_len);
      const auto semi = raw.find(';');
      if (semi != std::string::npos) raw.resize(semi);
      if (lower(raw) == lower(name)) return record_fields(rec, rec_len);
    }
    off += rec_len;
  }
  return std::nullopt;
}

std::optional<IsoEntry> IsoImage::find(const std::string& path) const {
  if (!valid_ || !root_) return std::nullopt;
  auto dir = read_extent(*root_, kMaxDirBytes);
  if (!dir) return std::nullopt;

  std::vector<std::string> parts;
  std::string part;
  for (char c : path) {
    if (c == '/' || c == '\\') {
      if (!part.empty()) parts.push_back(part);
      part.clear();
    } else {
      part.push_back(c);
    }
  }
  if (!part.empty()) parts.push_back(part);
  if (parts.empty()) return std::nullopt;

  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    const auto entry = find_in_dir(*dir, parts[i]);
    if (!entry || !entry->is_dir) return std::nullopt;
    dir = read_extent(*entry, kMaxDirBytes);
    if (!dir) return std::nullopt;
  }
  return find_in_dir(*dir, parts.back());
}

std::optional<Bytes> IsoImage::read_file(const std::string& path, uint32_t max_bytes) const {
  const auto entry = find(path);
  if (!entry || entry->is_dir) return std::nullopt;
  return read_extent(*entry, max_bytes);
}

std::vector<IsoRootEntry> IsoImage::root_entries() const {
  std::vector<IsoRootEntry> out;
  if (!valid_ || !root_) return out;
  auto dir = read_extent(*root_, kMaxDirBytes);
  if (!dir) return out;
  size_t off = 0;
  while (off < dir->size() && out.size() < 64) {
    const uint8_t rec_len = (*dir)[off];
    if (rec_len == 0) {
      off = (off / 2048 + 1) * 2048;
      continue;
    }
    if (rec_len < 34 || off + rec_len > dir->size()) break;
    const uint8_t* rec = dir->data() + off;
    const uint8_t name_len = rec[32];
    if (33 + name_len <= rec_len) {
      std::string raw(reinterpret_cast<const char*>(rec + 33), name_len);
      if (raw != std::string(1, '\0') && raw != std::string(1, '\1')) {
        const auto semi = raw.find(';');
        if (semi != std::string::npos) raw.resize(semi);
        const auto entry = record_fields(rec, rec_len);
        if (entry) out.push_back({raw, entry->size, entry->is_dir});
      }
    }
    off += rec_len;
  }
  return out;
}

std::optional<std::string> IsoImage::volume_id() const {
  if (!valid_ || volume_id_.empty()) return std::nullopt;
  return volume_id_;
}

}  // namespace pstools
