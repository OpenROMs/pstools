#include "pstools/sfo.h"

#include <algorithm>
#include <cstring>

namespace pstools {

namespace {
constexpr uint16_t kFormatUtf8Special = 0x0004;
constexpr uint16_t kFormatUtf8 = 0x0204;
constexpr uint16_t kFormatU32 = 0x0404;
constexpr size_t kHeaderLen = 20;
constexpr size_t kIndexEntryLen = 16;
constexpr uint32_t kMaxEntries = 1024;
constexpr uint32_t kMaxValueLen = 64 * 1024;
}  // namespace

Sfo Sfo::parse(const Bytes& data) {
  if (data.size() < kHeaderLen || std::memcmp(data.data(), "\0PSF", 4) != 0) {
    fail("missing \\0PSF header");
  }
  const uint32_t key_table_start = le32(data.data() + 8);
  const uint32_t data_table_start = le32(data.data() + 12);
  const uint32_t num_entries = le32(data.data() + 16);
  if (num_entries > kMaxEntries) fail("PARAM.SFO entry count exceeds cap");
  const uint64_t index_end = kHeaderLen + static_cast<uint64_t>(num_entries) * kIndexEntryLen;
  if (index_end > data.size()) fail("PARAM.SFO index table exceeds input");

  Sfo sfo;
  for (uint32_t i = 0; i < num_entries; ++i) {
    const size_t base = kHeaderLen + static_cast<size_t>(i) * kIndexEntryLen;
    const uint16_t key_offset = le16(data.data() + base);
    const uint16_t data_fmt = le16(data.data() + base + 2);
    const uint32_t data_len = le32(data.data() + base + 4);
    const uint32_t data_offset = le32(data.data() + base + 12);

    const uint64_t key_at = static_cast<uint64_t>(key_table_start) + key_offset;
    if (key_at >= data.size()) continue;
    const std::string key = cstr(data.data() + key_at, data.size() - key_at);

    const uint64_t value_at = static_cast<uint64_t>(data_table_start) + data_offset;
    const uint64_t capped = std::min<uint64_t>(data_len, kMaxValueLen);
    if (value_at >= data.size() || value_at + capped > data.size()) continue;
    const uint8_t* raw = data.data() + value_at;

    SfoValue value;
    if (data_fmt == kFormatU32) {
      if (capped < 4) continue;
      value.number = le32(raw);
    } else if (data_fmt == kFormatUtf8 || data_fmt == kFormatUtf8Special) {
      value.is_string = true;
      value.text = cstr(raw, static_cast<size_t>(capped));
    } else {
      continue;
    }
    sfo.values_[key] = value;
  }
  return sfo;
}

std::optional<std::string> Sfo::get_str(const std::string& key) const {
  const auto it = values_.find(key);
  if (it == values_.end() || !it->second.is_string) return std::nullopt;
  return it->second.text;
}

std::optional<uint32_t> Sfo::get_u32(const std::string& key) const {
  const auto it = values_.find(key);
  if (it == values_.end() || it->second.is_string) return std::nullopt;
  return it->second.number;
}

Bytes write_sfo(const std::vector<SfoEntry>& entries) {
  std::vector<const SfoEntry*> sorted;
  sorted.reserve(entries.size());
  for (const auto& entry : entries) sorted.push_back(&entry);
  std::sort(sorted.begin(), sorted.end(), [](const SfoEntry* a, const SfoEntry* b) { return a->key < b->key; });

  const uint64_t key_table_start = kHeaderLen + sorted.size() * kIndexEntryLen;
  uint64_t key_bytes = 0;
  for (const auto* entry : sorted) key_bytes += entry->key.size() + 1;
  const uint64_t data_table_start = (key_table_start + key_bytes + 3) & ~uint64_t(3);
  uint64_t data_bytes = 0;
  for (const auto* entry : sorted) data_bytes += entry->slot;

  Bytes out(static_cast<size_t>(data_table_start + data_bytes), 0);
  std::memcpy(out.data(), "\0PSF", 4);
  put_le32(out.data() + 4, 0x0101);
  put_le32(out.data() + 8, static_cast<uint32_t>(key_table_start));
  put_le32(out.data() + 12, static_cast<uint32_t>(data_table_start));
  put_le32(out.data() + 16, static_cast<uint32_t>(sorted.size()));

  uint32_t key_offset = 0;
  uint32_t data_offset = 0;
  for (size_t i = 0; i < sorted.size(); ++i) {
    const auto* entry = sorted[i];
    Bytes payload;
    uint16_t fmt = kFormatUtf8;
    if (entry->is_string) {
      payload.assign(entry->text.begin(), entry->text.end());
      payload.push_back(0);
    } else {
      fmt = kFormatU32;
      payload.resize(4);
      put_le32(payload.data(), entry->number);
    }
    if (payload.size() > entry->slot) {
      fail("PARAM.SFO " + entry->key + " value does not fit its slot");
    }
    const size_t index = kHeaderLen + i * kIndexEntryLen;
    out[index] = static_cast<uint8_t>(key_offset);
    out[index + 1] = static_cast<uint8_t>(key_offset >> 8);
    out[index + 2] = static_cast<uint8_t>(fmt);
    out[index + 3] = static_cast<uint8_t>(fmt >> 8);
    put_le32(out.data() + index + 4, static_cast<uint32_t>(payload.size()));
    put_le32(out.data() + index + 8, entry->slot);
    put_le32(out.data() + index + 12, data_offset);

    std::memcpy(out.data() + key_table_start + key_offset, entry->key.data(), entry->key.size());
    std::memcpy(out.data() + data_table_start + data_offset, payload.data(), payload.size());
    key_offset += static_cast<uint32_t>(entry->key.size() + 1);
    data_offset += entry->slot;
  }
  return out;
}

Sfb Sfb::parse(const Bytes& data) {
  if (data.size() < 0x20 || std::memcmp(data.data(), ".SFB", 4) != 0) fail("missing .SFB header");
  Sfb sfb;
  size_t off = 0x20;
  for (int i = 0; i < 256; ++i, off += 0x20) {
    if (off + 0x20 > data.size()) break;
    const uint8_t* entry = data.data() + off;
    const std::string key = cstr(entry, 0x10);
    if (key.empty()) break;
    const uint32_t value_off = be32(entry + 0x10);
    const uint32_t value_len = std::min<uint32_t>(be32(entry + 0x14), 4096);
    if (value_off >= data.size() || value_off + value_len > data.size()) continue;
    sfb.values_[key] = cstr(data.data() + value_off, value_len);
  }
  return sfb;
}

std::optional<std::string> Sfb::get(const std::string& key) const {
  const auto it = values_.find(key);
  if (it == values_.end()) return std::nullopt;
  return it->second;
}

}  // namespace pstools
