// SPDX-License-Identifier: GPL-3.0-or-later
// Non-bulk IOSurface values. A writer submits an IOCFSerialize array with
// [value,key] or [dictionary]. Other processes fetch one whole dictionary.
// The client owns the type conversion, including ReplayKit's color profile.
namespace surface_props_wire {
constexpr size_t kMaxBytes = 1u << 20;
constexpr size_t kMaxKeys = 512;
constexpr size_t kMaxNodes = 8192;
constexpr size_t kHeader = 12;

// Decode only the binary, non-indexed format sent by IOSurface. Bound work
// after resolving backreferences too. No references into incomplete objects,
// no unbounded container reservations, and no C++ pointers in shared state.
class SurfaceReader {
  const uint8_t* data;
  size_t length;
  size_t nodes = 0, payload = 0;
  std::vector<size_t> offsets;

  bool node(size_t& pos, Value& v, bool& last, unsigned depth, bool record) {
    if (depth > 32 || ++nodes > kMaxNodes || pos > length || length - pos < 4) return false;
    uint32_t tag;
    memcpy(&tag, data + pos, 4);
    size_t start = pos;
    pos += 4;
    last = tag >> 31;
    uint32_t kind = (tag >> 24) & 0x7f, n = tag & 0xffffff;
    if (kind == 12) {
      if (n >= offsets.size() || !offsets[n]) return false;
      size_t at = offsets[n];
      bool ignored;
      return node(at, v, ignored, depth + 1, false);
    }
    const size_t index = offsets.size();
    if (record) offsets.push_back(0);
    switch (kind) {
      case 1: case 2: case 3: {
        if (n > kMaxNodes || (kind == 1 && n > kMaxKeys)) return false;
        v.t = kind == 1 ? Value::kDict : kind == 2 ? Value::kArray : Value::kSet;
        for (uint32_t i = 0; i < n; ++i) {
          Value key, item;
          bool end;
          if (kind == 1) {
            if (!node(pos, key, end, depth + 1, record) || end || !key_ok(key)) return false;
          }
          if (!node(pos, item, end, depth + 1, record) || end != (i + 1 == n)) return false;
          if (kind == 1) v.dict.emplace_back(std::move(key.s), std::move(item));
          else v.arr.push_back(std::move(item));
        }
        break;
      }
      case 4:
        if (!n || n > 64 || length - pos < 8) return false;
        v.t = Value::kNumber;
        v.bits = n;
        memcpy(&v.num, data + pos, 8);
        pos += 8;
        break;
      case 8: case 9: case 10: {
        const size_t aligned = (size_t(n) + 3) & ~size_t(3);
        if (aligned > length - pos || n > kMaxBytes - payload) return false;
        if (kind == 8 && (!n || data[pos + n - 1])) return false;
        payload += n;
        v.t = kind == 10 ? Value::kData : Value::kString;
        v.s.assign(reinterpret_cast<const char*>(data + pos), n - (kind == 8));
        pos += aligned;
        break;
      }
      case 11:
        if (n > 1) return false;
        v.t = Value::kBool;
        v.b = n != 0;
        break;
      default:
        return false;
    }
    if (record) offsets[index] = start;
    return true;
  }

 public:
  SurfaceReader(const uint8_t* p, size_t n) : data(p), length(n) {}
  static bool key_ok(Value& key) {
    if (key.t != Value::kString) return false;
    if (!key.s.empty() && !key.s.back()) key.s.pop_back();
    return !key.s.empty() && key.s.size() <= 1024 && key.s.find('\0') == std::string::npos;
  }
  bool parse(Value& root) {
    if (length < 8 || length > kMaxBytes || memcmp(data, "\xd3\0\0\0", 4)) return false;
    size_t pos = 4;
    bool end;
    return node(pos, root, end, 0, true) && end && pos == length;
  }
};

bool set_attachment(Value& dict, const std::string& key, const Value& val) {
  for (auto& kv : dict.dict) {
    if (kv.first == key) { kv.second = val; return true; }
  }
  if (dict.dict.size() >= kMaxKeys) return false;
  dict.dict.emplace_back(key, val);
  return true;
}
}  // namespace surface_props_wire

int32_t surface_values(uint32_t selector, const std::string& in, std::vector<uint8_t>& so) {
  using namespace surface_props_wire;
  so.clear();
  if (in.size() < kHeader + 1 || in.size() > kHeader + kMaxBytes) return kIOReturnBadArgument;
  uint32_t id;
  memcpy(&id, in.data(), sizeof id);
  const auto* payload = reinterpret_cast<const uint8_t*>(in.data() + kHeader);
  size_t n = in.size() - kHeader;
  Value updates;
  std::string removal;
  if (selector == 9) {
    if (!SurfaceReader(payload, n).parse(updates) || updates.t != Value::kArray) return kIOReturnBadArgument;
    if (updates.arr.size() == 2) {
      if (!SurfaceReader::key_ok(updates.arr[1])) return kIOReturnBadArgument;
    } else if (updates.arr.size() != 1 || updates.arr[0].t != Value::kDict) {
      return kIOReturnBadArgument;
    }
  } else if (selector == 11) {
    if (n > 1025 || payload[n - 1] || memchr(payload, 0, n - 1)) return kIOReturnBadArgument;
    removal.assign(in.data() + kHeader, n - 1);
  } else if (selector != 10 || n != 1 || payload[0]) {
    return kIOReturnBadArgument;
  }
  for (unsigned attempt = 0; attempt < 8; ++attempt) {
    uint32_t generation = 0;
    std::vector<uint8_t> bytes;
    int32_t rc = iosurface::read_values(id, &generation, bytes);
    if (rc) return rc;
    if (bytes.size() > kMaxBytes) return kIOReturnNoSpace;
    Value dict;
    dict.t = Value::kDict;
    if (selector == 10) {
      if (bytes.empty()) bytes = serialize(dict);
      so.resize(kHeader + bytes.size(), 0);
      memcpy(so.data(), &id, 4);
      memcpy(so.data() + 4, &generation, 4);
      memcpy(so.data() + kHeader, bytes.data(), bytes.size());
      return 0;
    }
    if (!bytes.empty() && (!SurfaceReader(bytes.data(), bytes.size()).parse(dict) ||
                           dict.t != Value::kDict)) return kIOReturnBadArgument;
    if (selector == 11) {
      // The framework retains the name and original creation metadata
      // across a bulk reset. Keep remote readers consistent with its cache.
      for (auto it = dict.dict.begin(); it != dict.dict.end();) {
        const bool reserved = it->first == "IOSurfaceName" || it->first == "CreationProperties";
        if (removal.empty() ? !reserved : it->first == removal) it = dict.dict.erase(it);
        else ++it;
      }
    } else if (updates.arr.size() == 2) {
      if (!set_attachment(dict, updates.arr[1].s, updates.arr[0])) return kIOReturnNoSpace;
    } else {
      for (const auto& kv : updates.arr[0].dict)
        if (!set_attachment(dict, kv.first, kv.second)) return kIOReturnNoSpace;
    }
    auto next = serialize(dict);
    // Also enforce the object budget on the merged state, so a subsequent
    // reader can always reopen it, including after many small additions.
    Value verified;
    if (next.size() > kMaxBytes || !SurfaceReader(next.data(), next.size()).parse(verified))
      return kIOReturnNoSpace;
    rc = iosurface::write_values(id, &generation, next);
    if (rc == iosurface::kValuesRetry) continue;
    if (rc) return rc;
    so.resize(4);
    memcpy(so.data(), &generation, 4);
    return 0;
  }
  return kIOReturnNoResources;
}
