// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "binary_input.hpp"
#include "json_tree.hpp"
#include <array>
#include <blosc.h>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <utility>
#include <zlib.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef QPX_ANNDATA_ZARR3
#include "../ngff05/shard_index.hpp"
#include "../ngff05/zstd_chunk.hpp"
#endif

// Module-private, bounded local Zarr array decoding. The native host owns the
// complete store inventory/content identity and checks it around every call.
// This reader never publishes files, changes inputs or deserializes objects.
namespace qpx_zarr {
using namespace qpx_binary;
namespace json = qpx_native_json;
namespace fs = std::filesystem;
constexpr std::size_t mib = 1024u * 1024;
constexpr std::size_t metadata_limit = mib;
constexpr std::size_t chunk_limit = mib;
constexpr std::size_t encoded_limit = mib + 64u * 1024;
constexpr std::size_t json_workspace = 4u * mib;

inline bool same_metadata(const json::Tree &left, const json::Node &a,
                          const json::Tree &right, const json::Node &b,
                          qpx_reader_cancel_v1 cancel, std::string_view ignored = {}) {
  poll(cancel);
  if (a.kind != b.kind) return false;
  switch (a.kind) {
  case json::Kind::String: return a.value == b.value;
  case json::Kind::Number:
  case json::Kind::Boolean: return a.raw == b.raw;
  case json::Kind::Null: return true;
  case json::Kind::Array:
    if (a.children.size() != b.children.size()) return false;
    for (std::size_t at = 0; at < a.children.size(); ++at)
      if (!same_metadata(left, left.nodes[a.children[at]], right,
                         right.nodes[b.children[at]], cancel)) return false;
    return true;
  case json::Kind::Object:
    if (a.children.size() - bool(!ignored.empty() && left.find(a, ignored)) !=
        b.children.size() - bool(!ignored.empty() && right.find(b, ignored))) return false;
    for (const auto child : a.children) {
      const auto &source = left.nodes[child];
      if (!ignored.empty() && source.key == ignored) continue;
      const auto *other = right.find(b, source.key);
      if (!other || !same_metadata(left, source, right, *other, cancel)) return false;
    }
    return true;
  }
  return false;
}

#ifdef QPX_ANNDATA_ZARR3
inline constexpr std::string_view consolidation_key = "consolidated_metadata";
inline const json::Node *inline_metadata(const json::Tree &tree, const json::Node &root, bool version3 = true) {
  const auto *inline_group = tree.find(root, consolidation_key);
  if (!inline_group || inline_group->kind == json::Kind::Null) return nullptr;
  if (version3)
    valid(json::string(tree.get(root, "node_type")) == "group", "Only Zarr3 groups can consolidate metadata");
  tree.keys(*inline_group, {"kind", "must_understand", "metadata"});
  const auto &required = tree.get(*inline_group, "must_understand");
  valid(json::string(tree.get(*inline_group, "kind")) == "inline" &&
            required.kind == json::Kind::Boolean && required.raw == "false",
        "Unsupported Zarr3 inline consolidated metadata envelope");
  const auto &members = tree.get(*inline_group, "metadata");
  valid(members.kind == json::Kind::Object, "Zarr3 inline consolidated metadata must map member keys");
  return &members;
}
#endif

struct Buffer {
  std::unique_ptr<std::uint8_t[]> data;
  std::size_t size = 0;
  Buffer() = default;
  explicit Buffer(std::size_t n) : data(n ? new std::uint8_t[n] : nullptr), size(n) {}
  Buffer(Buffer &&) = default;
  Buffer &operator=(Buffer &&) = default;
  Bytes bytes() const { return {data.get(), size}; }
  void clear() { data.reset(); size = 0; }
};

inline bool key(std::string_view value) {
  if (value.empty() || value.size() > 4096 || value.find_first_of("\\:") != std::string_view::npos)
    return false;
  std::size_t at = 0;
  while (at < value.size()) {
    const auto end = value.find('/', at);
    const auto part = value.substr(at, end == std::string_view::npos ? value.size() - at : end - at);
    if (part.empty() || part == "." || part == "..") return false;
    if (end == std::string_view::npos) return true;
    at = end + 1;
  }
  return false;
}

struct WinHandle {
  HANDLE value = INVALID_HANDLE_VALUE;
  explicit WinHandle(HANDLE h = INVALID_HANDLE_VALUE) : value(h) {}
  ~WinHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
  WinHandle(const WinHandle &) = delete;
  WinHandle &operator=(const WinHandle &) = delete;
};

inline std::wstring final_path(HANDLE handle) {
  std::array<wchar_t, 8192> name{};
  const auto n = GetFinalPathNameByHandleW(handle, name.data(), DWORD(name.size()), FILE_NAME_NORMALIZED);
  valid(n && n < name.size(), "Cannot resolve bounded local store file identity");
  return {name.data(), n};
}

class Store {
  fs::path root_;
  WinHandle root_handle_;
  std::wstring final_root_;
  std::uint64_t file_limit_;

  static void directory(const fs::path &path) {
    const auto attributes = GetFileAttributesW(path.c_str());
    valid(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
              !(attributes & FILE_ATTRIBUTE_REPARSE_POINT),
          "Store ancestors must be existing ordinary directories");
  }
public:
  const bool version3;
  Store(const fs::path &root, std::uint64_t file_limit, qpx_reader_cancel_v1 cancel, bool v3 = false)
      : root_(root), file_limit_(file_limit), version3(v3) {
    require(root.is_absolute() && root.lexically_normal() == root &&
                root.u8string().size() <= 4096,
            "Zarr store path must be absolute and lexically normalized");
    const auto drive = GetDriveTypeW(root.root_path().c_str());
    require(drive == DRIVE_FIXED || drive == DRIVE_REMOVABLE || drive == DRIVE_RAMDISK,
            "Zarr provider accepts a local filesystem store only");
    for (auto path = root; !path.empty();) {
      poll(cancel); directory(path);
      const auto parent = path.parent_path();
      if (parent == path) break;
      path = parent;
    }
    root_handle_.value = CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                     nullptr, OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    valid(root_handle_.value != INVALID_HANDLE_VALUE, "Cannot lease local Zarr store directory");
    final_root_ = final_path(root_handle_.value);
    while (!final_root_.empty() && final_root_.back() == L'\\') final_root_.pop_back();
  }
  fs::path path(std::string_view relative, qpx_reader_cancel_v1 cancel) const {
    require(key(relative), "Zarr member key is not a bounded relative path");
    utf8(relative, cancel);
    auto result = root_ / fs::u8path(relative);
    valid(result.u8string().size() <= 4096, "Zarr member absolute path exceeds limit");
    return result;
  }
  bool exists(std::string_view relative, qpx_reader_cancel_v1 cancel) const {
    poll(cancel);
    const auto full = path(relative, cancel);
    const auto attributes = GetFileAttributesW(full.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
      const auto error = GetLastError();
      valid(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND,
            "Cannot observe Zarr member");
      return false;
    }
    valid(!(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)),
          "Zarr selected member must be an ordinary file");
    return true;
  }
  template<class F> auto read_file(std::string_view relative, qpx_reader_cancel_v1 cancel, F &&action) const {
    poll(cancel);
    const auto full = path(relative, cancel);
    for (auto parent = full.parent_path(); parent != root_;) {
      directory(parent);
      const auto next = parent.parent_path();
      valid(next != parent && !next.empty(), "Zarr member escapes the selected store");
      parent = next;
    }
    WinHandle file(CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
                              nullptr));
    valid(file.value != INVALID_HANDLE_VALUE && GetFileType(file.value) == FILE_TYPE_DISK,
          "Cannot lease ordinary Zarr member");
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    valid(GetFileInformationByHandleEx(file.value, FileAttributeTagInfo, &attributes, sizeof(attributes)) &&
              !(attributes.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)),
          "Zarr member must not be a directory or reparse point");
    const auto actual = final_path(file.value);
    valid(actual.size() > final_root_.size() && actual[final_root_.size()] == L'\\' &&
              CompareStringOrdinal(actual.data(), int(final_root_.size()), final_root_.data(),
                                   int(final_root_.size()), TRUE) == CSTR_EQUAL,
          "Opened Zarr member is outside the selected directory");
    LARGE_INTEGER size{};
    valid(GetFileSizeEx(file.value, &size) && size.QuadPart > 0 && std::uint64_t(size.QuadPart) <= file_limit_,
          "Zarr member exceeds selected file allowance");
    const auto length = std::uint64_t(size.QuadPart);
    auto read_range = [&](std::uint64_t offset, std::size_t bytes) {
      valid(offset <= length && bytes <= length - offset, "Zarr byte range is outside its member");
      LARGE_INTEGER start{}; start.QuadPart = LONGLONG(offset);
      valid(SetFilePointerEx(file.value, start, nullptr, FILE_BEGIN), "Cannot seek within Zarr member");
      Buffer result(bytes);
      for (std::size_t at = 0; at < bytes;) {
        poll(cancel);
        const auto take = DWORD(std::min<std::size_t>(64u * 1024, bytes - at));
        DWORD got = 0;
        valid(ReadFile(file.value, result.data.get() + at, take, &got, nullptr) && got == take,
              "Zarr member changed or became truncated during read");
        at += got;
      }
      return result;
    };
    auto result = action(length, read_range);
    LARGE_INTEGER after{};
    valid(GetFileSizeEx(file.value, &after) && after.QuadPart == size.QuadPart, "Zarr member size changed during read");
    poll(cancel);
    return result;
  }
  Buffer read(std::string_view relative, std::size_t allowance, qpx_reader_cancel_v1 cancel) const {
    return read_file(relative, cancel, [&](std::uint64_t length, const auto &read_range) {
      valid(length <= allowance, "Zarr member exceeds selected decoded allowance");
      return read_range(0, std::size_t(length));
    });
  }
  template<class F> auto metadata(std::string_view relative, qpx_reader_cancel_v1 cancel,
                                  F &&action) const {
    const auto bytes = read(relative, metadata_limit, cancel);
    Arena arena(json_workspace);
    json::Tree tree(bytes.bytes().view(), &arena.memory, cancel, 4096, 8192, version3 ? 18 : 16);
#ifdef QPX_ANNDATA_ZARR3
    if (version3) verify_inline_metadata(relative, tree, cancel);
#endif
    if (!version3 && relative != ".zmetadata" && exists(".zmetadata", cancel)) {
      // Two bounded parse trees coexist only during this comparison. The
      // provider reserves12MiB fixed workspace before any sparse-index storage.
      // Never allow a stale consolidated view to disagree with selected member
      // bytes that the native source/content authority actually observes.
      const auto consolidated = read(".zmetadata", metadata_limit, cancel);
      Arena comparison(json_workspace);
      json::Tree other(consolidated.bytes().view(), &comparison.memory, cancel, 4096, 8192, 18);
      const auto &root = other.root();
      other.keys(root, {"zarr_consolidated_format", "metadata"});
      valid(json::integer(other.get(root, "zarr_consolidated_format")) == 1,
            "Unsupported Zarr consolidated metadata version");
      const auto &members = other.get(root, "metadata");
      const auto *selected = other.find(members, relative);
      std::string_view ignored;
#ifdef QPX_ANNDATA_ZARR3
      constexpr std::string_view group_leaf = "/.zgroup";
      if (selected && relative.size() > group_leaf.size() &&
          relative.substr(relative.size() - group_leaf.size()) == group_leaf) {
        // Zarr-Python 3 also emits empty inline group markers inside Zarr 2's
        // .zmetadata catalogue. Physical .zgroup files still use Zarr 2.
        const auto *marker = inline_metadata(other, *selected, false);
        if (marker && marker->children.empty()) ignored = consolidation_key;
      }
#endif
      valid(selected && same_metadata(tree, tree.root(), other, *selected, cancel, ignored),
            "Selected consolidated metadata disagrees with physical member");
    }
    return action(tree, tree.root());
  }
#ifdef QPX_ANNDATA_ZARR3
  void verify_inline_metadata(std::string_view relative, const json::Tree &physical,
                              qpx_reader_cancel_v1 cancel) const {
    (void)inline_metadata(physical, physical.root());
    if (relative == "zarr.json") return;
    constexpr std::string_view suffix = "/zarr.json";
    valid(relative.size() > suffix.size() && relative.substr(relative.size() - suffix.size()) == suffix,
          "Requires a physical Zarr3 metadata member");
    const auto element = relative.substr(0, relative.size() - suffix.size());
    for (std::size_t at = 0; at != std::string_view::npos; at = element.find('/', at ? at + 1 : 0)) {
      poll(cancel);
      const auto ancestor_key = at ? std::string(element.substr(0, at)) + std::string(suffix) : "zarr.json";
      const auto ancestor = read(ancestor_key, metadata_limit, cancel);
      Arena comparison(json_workspace);
      const json::Tree tree(ancestor.bytes().view(), &comparison.memory, cancel, 4096, 8192, 18);
      const auto *members = inline_metadata(tree, tree.root());
      if (!members) continue;
      const auto *selected = tree.find(*members, element.substr(at ? at + 1 : 0));
      valid(selected, "Selected member is absent from Zarr3 inline consolidated metadata");
      const auto *nested = inline_metadata(tree, *selected);
      // Zarr-Python leaves an empty inline marker on copied groups after
      // flattening their children into the ancestor's relative-key catalogue.
      const auto ignored = nested && nested->children.empty() ? consolidation_key : std::string_view{};
      valid(same_metadata(physical, physical.root(), tree, *selected, cancel, ignored),
            "Selected Zarr3 inline consolidated metadata disagrees with physical member");
    }
  }
#endif
  std::string member(const std::string &prefix, std::string_view v2_key) const {
    return (prefix.empty() ? std::string{} : prefix + "/") + std::string(version3 ? "zarr.json" : v2_key);
  }
  template<class F> auto attributes(const std::string &prefix, qpx_reader_cancel_v1 cancel, F &&action) const {
    return metadata(member(prefix, ".zattrs"), cancel, [&](const json::Tree &tree, const json::Node &root) {
      const auto &attrs = version3 ? tree.get(root, "attributes") : root;
      valid(attrs.kind == json::Kind::Object, "Zarr attributes must be an object");
      return action(tree, attrs);
    });
  }
};

enum class Kind { Unsigned, Signed, Floating, Utf8, Boolean };
struct Number { Kind kind = Kind::Unsigned; std::uint64_t u = 0; std::int64_t i = 0; double f = 0; };
inline std::uint64_t index(const Number &n) {
  if (n.kind == Kind::Unsigned) return n.u;
  valid(n.kind == Kind::Signed && n.i >= 0, "Sparse index/shape must be a nonnegative integer");
  return std::uint64_t(n.i);
}
inline std::uint64_t count(const Number &n) {
  if (n.kind != Kind::Floating) return index(n);
  valid(std::isfinite(n.f) && n.f >= 0 && n.f < std::ldexp(1., 64) && n.f == std::floor(n.f),
        "Count values must be finite exact nonnegative UInt64 integers");
  return std::uint64_t(n.f);
}
inline bool exactly_representable(std::uint64_t magnitude) {
  if (!magnitude) return true;
  while (!(magnitude & 1)) magnitude >>= 1;
  return magnitude <= UINT64_C(9007199254740991);
}
inline double continuous(const Number &n) {
  if (n.kind == Kind::Floating) {
    valid(std::isfinite(n.f), "Continuous matrix values must be finite"); return n.f;
  }
  if (n.kind == Kind::Unsigned) {
    valid(exactly_representable(n.u), "Integer to continuous conversion loses precision"); return double(n.u);
  }
  valid(n.kind == Kind::Signed, "Invalid matrix numeric kind");
  const auto magnitude = n.i < 0 ? std::uint64_t(-(n.i + 1)) + 1 : std::uint64_t(n.i);
  valid(exactly_representable(magnitude), "Integer to continuous conversion loses precision"); return double(n.i);
}

struct InflateAllocator {
  std::size_t used = 0;
  static voidpf allocate(voidpf context, uInt count, uInt width) {
    auto &self = *static_cast<InflateAllocator *>(context);
    const auto available = 512u * 1024 - self.used;
    if (!width || available < sizeof(std::size_t) ||
        std::size_t(count) > (available - sizeof(std::size_t)) / width) return nullptr;
    const auto n = std::size_t(count) * width;
    auto *p = static_cast<std::size_t *>(std::malloc(n + sizeof(std::size_t)));
    if (!p) return nullptr;
    *p = n + sizeof(std::size_t); self.used += *p; return p + 1;
  }
  static void release(voidpf context, voidpf value) {
    if (!value) return;
    auto *p = static_cast<std::size_t *>(value) - 1;
    static_cast<InflateAllocator *>(context)->used -= *p; std::free(p);
  }
};

enum class Codec { Raw, Zlib, Gzip, BloscLz4, BloscLz };

inline Codec parse_codec(const json::Tree &tree, const json::Node &compressor) {
  if (compressor.kind == json::Kind::Null) return Codec::Raw;
  const auto id = json::string(tree.get(compressor, "id"));
  if (id == "blosc") {
    tree.keys(compressor, {"id", "cname", "clevel", "shuffle", "blocksize"});
    const auto name = json::string(tree.get(compressor, "cname"));
    valid(name == "lz4" || name == "blosclz", "Zarr Blosc requires LZ4 or BloscLZ");
    const auto &shuffle = tree.get(compressor, "shuffle");
    valid(json::integer(tree.get(compressor, "clevel")) <= 9 &&
              ((shuffle.kind == json::Kind::Number && shuffle.raw == "-1") || json::integer(shuffle) <= 2) &&
              json::integer(tree.get(compressor, "blocksize")) <= chunk_limit,
          "Invalid Zarr Blosc compressor metadata");
    return name == "lz4" ? Codec::BloscLz4 : Codec::BloscLz;
  }
  valid(id == "zlib" || id == "gzip", "Unadmitted Zarr compressor");
  tree.keys(compressor, {"id", "level"});
  if (const auto *level = tree.find(compressor, "level")) {
    std::int64_t n = 0;
    const auto parsed = std::from_chars(level->raw.data(), level->raw.data() + level->raw.size(), n);
    valid(level->kind == json::Kind::Number && parsed.ec == std::errc{} &&
              parsed.ptr == level->raw.data() + level->raw.size() && n >= (id == "gzip" ? 0 : -1) && n <= 9,
          "Invalid Zarr compression-level metadata");
  }
  return id == "gzip" ? Codec::Gzip : Codec::Zlib;
}

inline Buffer decode_blosc(const Buffer &encoded, Codec codec, std::size_t maximum,
                           std::size_t expected, qpx_reader_cancel_v1 cancel) {
  poll(cancel);
  const auto *input = encoded.data.get();
  std::size_t size = 0;
  valid(encoded.size >= BLOSC_MIN_HEADER_LENGTH && input[0] == BLOSC_VERSION_FORMAT &&
            blosc_cbuffer_validate(input, encoded.size, &size) == 0 && size && size <= maximum &&
            (!expected || size == expected),
        "Invalid Zarr Blosc header or decoded chunk size");
  std::size_t header_size = 0, compressed_size = 0, block_size = 0, type_size = 0;
  int flags = 0;
  blosc_cbuffer_sizes(input, &header_size, &compressed_size, &block_size);
  blosc_cbuffer_metainfo(input, &type_size, &flags);
  const auto *library = blosc_cbuffer_complib(input);
  valid(header_size == size && compressed_size == encoded.size && block_size && block_size <= size &&
            type_size && type_size <= BLOSC_MAX_TYPESIZE && library &&
            std::string_view(library) == (codec == Codec::BloscLz4 ? "LZ4" : "BloscLZ") &&
            (!(flags & BLOSC_MEMCPYED) || compressed_size == size + BLOSC_MIN_HEADER_LENGTH),
        "Zarr Blosc frame does not match compressor metadata or chunk bounds");
  Buffer decoded(size);
  const auto written = blosc_decompress_ctx(input, decoded.data.get(), size, 1);
  poll(cancel);
  valid(written > 0 && std::size_t(written) == size, "Corrupt Zarr Blosc payload");
  return decoded;
}

inline Buffer decode_chunk(Buffer encoded, Codec codec, std::size_t maximum,
                      std::size_t expected, qpx_reader_cancel_v1 cancel) {
  if (codec == Codec::Raw) {
    valid(encoded.size <= maximum && (!expected || encoded.size == expected), "Raw Zarr chunk size differs");
    return encoded;
  }
  if (codec == Codec::BloscLz4 || codec == Codec::BloscLz)
    return decode_blosc(encoded, codec, maximum, expected, cancel);
  Buffer decoded(maximum);
  InflateAllocator allocator; z_stream stream{};
  stream.zalloc = InflateAllocator::allocate; stream.zfree = InflateAllocator::release; stream.opaque = &allocator;
  valid(inflateInit2(&stream, codec == Codec::Gzip ? 31 : 15) == Z_OK, "Cannot initialize bounded Zarr codec");
  struct End { z_stream *s; ~End() { inflateEnd(s); } } end{&stream};
  stream.next_in = encoded.data.get(); stream.avail_in = uInt(encoded.size);
  stream.next_out = decoded.data.get(); stream.avail_out = uInt(decoded.size);
  int status = Z_OK;
  while (status == Z_OK) { poll(cancel); status = ::inflate(&stream, Z_FINISH); }
  valid(status == Z_STREAM_END && stream.total_in == encoded.size &&
            stream.total_out <= maximum && (!expected || stream.total_out == expected),
        "Corrupt, oversized, truncated or trailing Zarr compressed chunk");
  decoded.size = std::size_t(stream.total_out); poll(cancel); return decoded;
}

inline Number integer_fill(const json::Node &node, Kind kind) {
  valid(node.kind == json::Kind::Number, "Integral Zarr fills require an exact JSON integer token");
  Number n; n.kind = kind;
  if (kind == Kind::Unsigned) n.u = node.raw == "-0" ? 0 : json::integer(node);
  else {
    const auto r = std::from_chars(node.raw.data(), node.raw.data() + node.raw.size(), n.i);
    valid(r.ec == std::errc{} && r.ptr == node.raw.data() + node.raw.size(),
          "Signed Zarr fill is outside exact integer range");
  }
  return n;
}

class Array {
  Store &store_;
  std::string prefix_, separator_ = ".", cached_key_;
  Codec codec_ = Codec::Raw;
  Buffer cache_;
  Number fill_;
  bool undefined_fill_ = false, empty_string_fill_ = false, fortran_ = false, big_ = false;
  std::size_t element_bytes_ = 0, chunk_elements_ = 0, decoded_bytes_ = 0;
  void dimensions(const json::Tree &tree, const json::Node &dims, const json::Node &block, bool allow_scalar = false) {
    const auto &extents = tree.array(dims), &edges = tree.array(block);
    valid(extents.size() <= 2 && (!extents.empty() || allow_scalar) && edges.size() == extents.size(),
          "Zarr array rank/chunk rank is unsupported");
    rank = extents.size(); chunk_elements_ = 1;
    if (!rank) shape[0] = chunks[0] = 1;
    for (std::size_t axis = 0; axis < rank; ++axis) {
      shape[axis] = json::integer(tree.nodes[extents[axis]]);
      chunks[axis] = json::integer(tree.nodes[edges[axis]]);
      valid(shape[axis] <= INT64_MAX && chunks[axis] && chunks[axis] <= chunk_limit / chunk_elements_,
            "Zarr dimensions/chunks exceed bounds");
      chunk_elements_ *= std::size_t(chunks[axis]);
    }
  }
  void size_and_fill(const json::Node &fill) {
    undefined_fill_ = fill.kind == json::Kind::Null;
    fill_.kind = kind;
    if (kind == Kind::Utf8) {
      empty_string_fill_ = fill.kind == json::Kind::String && fill.value.empty();
      valid(rank <= 1 && chunk_elements_ <= (chunk_limit - 4) / 4, "String index rank or chunk size exceeds bounds");
      valid(undefined_fill_ || (fill.kind == json::Kind::Number && fill.raw == "0") ||
                empty_string_fill_, "Unsupported string-array fill metadata");
    } else {
      valid(chunk_elements_ <= chunk_limit / element_bytes_, "Decoded numeric chunk exceeds1MiB");
      decoded_bytes_ = chunk_elements_ * element_bytes_;
      if (!undefined_fill_) {
        if (kind == Kind::Boolean) {
          valid(fill.kind == json::Kind::Boolean, "Zarr boolean mask requires a typed fill");
          fill_.u = fill.raw == "true";
        } else if (kind == Kind::Floating) {
          fill_.f = json::real(fill);
          if (element_bytes_ == 4) { fill_.f = float(fill_.f); valid(std::isfinite(fill_.f), "Float32 fill overflow"); }
        } else {
          fill_ = integer_fill(fill, kind);
          if (kind == Kind::Unsigned && element_bytes_ < 8)
            valid(fill_.u < (UINT64_C(1) << (8 * element_bytes_)), "Unsigned fill overflow");
          if (kind == Kind::Signed && element_bytes_ < 8) {
            const auto maximum = std::int64_t(UINT64_C(1) << (8 * element_bytes_ - 1));
            valid(fill_.i >= -maximum && fill_.i < maximum, "Signed fill overflow");
          }
        }
      }
    }
  }
#ifdef QPX_ANNDATA_ZARR3
  std::array<std::uint64_t, 2> chunks_per_shard_{1, 1};
  std::size_t shard_entries_ = 0;
  bool index_at_start_ = false, zstd_ = false, zstd_checksum_ = false;
  qpx::detail::ShardIndexEncoding index_encoding_;

  static std::string_view codec_name(const json::Tree &tree, const json::Node &codec) {
    tree.keys(codec, {"name", "configuration"});
    return json::string(tree.get(codec, "name"));
  }
  static bool endian(const json::Tree &tree, const json::Node &codec, bool required) {
    const auto *settings = tree.find(codec, "configuration");
    if (!required && !settings) return false;
    valid(settings != nullptr, "Zarr bytes codec needs endian metadata");
    tree.keys(*settings, {"endian"});
    const auto *part = tree.find(*settings, "endian");
    if (!required && !part) return false;
    valid(part != nullptr, "Zarr bytes codec needs endian metadata");
    const auto order = json::string(*part);
    valid(order == "little" || order == "big", "Invalid Zarr bytes endian");
    return order == "big";
  }
  static void empty_settings(const json::Tree &tree, const json::Node &codec) {
    if (const auto *settings = tree.find(codec, "configuration")) tree.keys(*settings, {});
  }
  void decode_metadata3(const json::Tree &tree, const json::Node &root, bool allow_scalar_string) {
    tree.keys(root, {"zarr_format", "node_type", "shape", "data_type", "chunk_grid", "chunk_key_encoding",
                     "fill_value", "codecs", "attributes", "storage_transformers", "dimension_names"});
    valid(json::integer(tree.get(root, "zarr_format")) == 3 && json::string(tree.get(root, "node_type")) == "array",
          "Requires Zarr3 array metadata");
    if (const auto *transformers = tree.find(root, "storage_transformers"))
      valid(tree.array(*transformers).empty(), "Zarr storage transformers are unsupported");
    const auto dtype = json::string(tree.get(root, "data_type"));
    if (dtype == "string") kind = Kind::Utf8;
    else if (dtype == "bool") { kind = Kind::Boolean; element_bytes_ = 1; }
    else {
      const auto digit = dtype.find_first_of("0123456789");
      const auto name = dtype.substr(0, digit);
      const auto width = digit == std::string_view::npos ? std::string_view{} : dtype.substr(digit);
      valid(name == "uint" || name == "int" || name == "float", "Unsupported Zarr3 scalar type");
      kind = name == "uint" ? Kind::Unsigned : name == "int" ? Kind::Signed : Kind::Floating;
      valid(width == "32" || width == "64" || (kind != Kind::Floating && (width == "8" || width == "16")),
            "Unsupported Zarr3 scalar precision");
      element_bytes_ = width == "8" ? 1 : width == "16" ? 2 : width == "32" ? 4 : 8;
    }
    const auto &key_codec = tree.get(root, "chunk_key_encoding");
    valid(codec_name(tree, key_codec) == "default", "Zarr3 requires default chunk keys");
    separator_ = "/";
    if (const auto *settings = tree.find(key_codec, "configuration")) {
      tree.keys(*settings, {"separator"});
      if (const auto *separator = tree.find(*settings, "separator")) separator_ = json::string(*separator);
    }
    valid(separator_ == "/" || separator_ == ".", "Unsupported Zarr3 chunk-key separator");
    const auto &grid = tree.get(root, "chunk_grid");
    valid(codec_name(tree, grid) == "regular", "Zarr3 requires a regular chunk grid");
    const auto &grid_settings = tree.get(grid, "configuration");
    tree.keys(grid_settings, {"chunk_shape"});
    const auto &outer = tree.get(grid_settings, "chunk_shape");
    const auto &outer_codecs = tree.array(tree.get(root, "codecs"));
    valid(!outer_codecs.empty(), "Zarr3 requires an array serializer");
    const auto *block = &outer;
    const auto *codecs = &outer_codecs;
    const auto &first = tree.nodes[outer_codecs[0]];
    if (codec_name(tree, first) == "sharding_indexed") {
      valid(outer_codecs.size() == 1, "Zarr3 outer shard codecs are unsupported");
      const auto &shard = tree.get(first, "configuration");
      tree.keys(shard, {"chunk_shape", "codecs", "index_codecs", "index_location"});
      block = &tree.get(shard, "chunk_shape");
      codecs = &tree.array(tree.get(shard, "codecs"));
      const auto &index = tree.array(tree.get(shard, "index_codecs"));
      valid((index.size() == 1 || index.size() == 2) && codec_name(tree, tree.nodes[index[0]]) == "bytes",
            "Zarr3 shard indexes require bytes with optional CRC32C");
      index_encoding_.big_endian = endian(tree, tree.nodes[index[0]], true);
      index_encoding_.crc32c = index.size() == 2;
      if (index_encoding_.crc32c) {
        valid(codec_name(tree, tree.nodes[index[1]]) == "crc32c", "Unsupported Zarr3 shard index checksum");
        empty_settings(tree, tree.nodes[index[1]]);
      }
      if (const auto *location = tree.find(shard, "index_location")) {
        const auto value = json::string(*location);
        valid(value == "start" || value == "end", "Unknown Zarr3 shard index location");
        index_at_start_ = value == "start";
      }
      shard_entries_ = 1;
    }
    dimensions(tree, tree.get(root, "shape"), *block, allow_scalar_string && kind == Kind::Utf8);
    if (shard_entries_) {
      const auto &extent = tree.array(outer);
      valid(extent.size() == rank, "Zarr3 shard rank differs from chunk rank");
      for (std::size_t axis = 0; axis < rank; ++axis) {
        const auto edge = json::integer(tree.nodes[extent[axis]]);
        const auto ratio = edge / chunks[axis];
        valid(ratio && edge % chunks[axis] == 0 && ratio <= qpx::detail::shard_index_max_entries / shard_entries_,
              "Zarr3 shard does not divide into bounded regular chunks");
        chunks_per_shard_[axis] = ratio;
        shard_entries_ *= std::size_t(ratio);
      }
    }
    valid(codecs->size() == 1 || codecs->size() == 2, "Unsupported Zarr3 inner codec chain");
    const auto &serializer = tree.nodes[(*codecs)[0]];
    if (kind == Kind::Utf8) {
      valid(codec_name(tree, serializer) == "vlen-utf8", "Zarr3 strings require VLenUTF8");
      empty_settings(tree, serializer);
    } else {
      valid(codec_name(tree, serializer) == "bytes", "Zarr3 numbers require the bytes codec");
      big_ = endian(tree, serializer, element_bytes_ > 1);
    }
    zstd_ = codecs->size() == 2;
    if (zstd_) {
      const auto &compressor = tree.nodes[(*codecs)[1]];
      valid(codec_name(tree, compressor) == "zstd", "Unsupported Zarr3 chunk compressor");
      const auto &settings = tree.get(compressor, "configuration");
      tree.keys(settings, {"level", "checksum"});
      const auto &checksum = tree.get(settings, "checksum");
      valid(checksum.kind == json::Kind::Boolean, "Zarr3 Zstandard checksum must be boolean");
      zstd_checksum_ = checksum.raw == "true";
      (void)integer_fill(tree.get(settings, "level"), Kind::Signed);
    }
    const auto &fill = tree.get(root, "fill_value");
    valid(kind != Kind::Utf8 || fill.kind == json::Kind::String, "Zarr3 string fill must be a string");
    size_and_fill(fill);
    valid(!undefined_fill_, "Zarr3 arrays require a typed fill");
  }
  Buffer read_chunk3(const std::string &relative, const std::array<std::uint64_t, 2> &coordinate,
                     qpx_reader_cancel_v1 cancel) const {
    if (!shard_entries_) return store_.read(relative, encoded_limit, cancel);
    const auto index_size = qpx::detail::shard_index_encoded_bytes(shard_entries_, index_encoding_);
    return store_.read_file(relative, cancel, [&](std::uint64_t length, const auto &read_range) {
      valid(length >= index_size, "Zarr3 shard is shorter than the index");
      const auto bytes = read_range(index_at_start_ ? 0 : length - index_size, index_size);
      const auto *start = bytes.data.get();
      std::vector<qpx::detail::ShardChunkRange> ranges;
      try {
        ranges = qpx::detail::decode_shard_index({start, start + bytes.size}, length, index_at_start_,
                                                encoded_limit, index_encoding_);
      } catch (const std::invalid_argument &) {
        fail("Invalid Zarr3 shard index ranges or CRC32C");
      }
      const auto ordinal = (coordinate[0] % chunks_per_shard_[0]) * chunks_per_shard_[1] +
                           coordinate[1] % chunks_per_shard_[1];
      const auto &range = ranges[std::size_t(ordinal)];
      return range.length ? read_range(range.offset, std::size_t(range.length)) : Buffer{};
    });
  }
  Buffer decode_chunk3(Buffer encoded, qpx_reader_cancel_v1 cancel) const {
    const auto maximum = kind == Kind::Utf8 ? chunk_limit : decoded_bytes_;
    const auto expected = kind == Kind::Utf8 ? 0 : decoded_bytes_;
    if (!zstd_) return decode_chunk(std::move(encoded), Codec::Raw, maximum, expected, cancel);
    poll(cancel);
    const auto size = expected ? expected : ZSTD_getFrameContentSize(encoded.data.get(), encoded.size);
    valid(size > 0 && size <= maximum, "Invalid or oversized Zarr3 Zstandard content size");
    Buffer decoded(static_cast<std::size_t>(size));
    try {
      valid(qpx::detail::decode_ngff05_zstd_frame(encoded.data.get(), encoded.size, decoded.data.get(), decoded.size,
                                                 chunk_limit, zstd_checksum_), "Corrupt Zarr3 Zstandard payload");
    } catch (const std::invalid_argument &) {
      fail("Invalid Zarr3 Zstandard frame");
    }
    poll(cancel);
    return decoded;
  }
#endif
  void load(const std::array<std::uint64_t, 2> &coordinate, qpx_reader_cancel_v1 cancel, bool permit_empty_fill = false) {
    const auto cache_key = std::to_string(coordinate[0]) +
        (rank == 2 ? separator_ + std::to_string(coordinate[1]) : std::string{});
    if (cached_key_ == cache_key) return;
    auto relative = prefix_ + "/" + cache_key;
#ifdef QPX_ANNDATA_ZARR3
    if (store_.version3) {
      relative = prefix_ + "/c";
      if (rank) relative += separator_ + std::to_string(coordinate[0] / chunks_per_shard_[0]);
      if (rank == 2) relative += separator_ + std::to_string(coordinate[1] / chunks_per_shard_[1]);
    }
#endif
    Buffer next;
    if (store_.exists(relative, cancel)) {
#ifdef QPX_ANNDATA_ZARR3
      if (store_.version3) {
        auto encoded = read_chunk3(relative, coordinate, cancel);
        if (encoded.size) next = decode_chunk3(std::move(encoded), cancel);
      } else
#endif
        next = decode_chunk(store_.read(relative, encoded_limit, cancel), codec_,
                           kind == Kind::Utf8 ? chunk_limit : decoded_bytes_,
                           kind == Kind::Utf8 ? 0 : decoded_bytes_, cancel);
    }
    if (!next.size) {
      valid(kind == Kind::Utf8 ? (permit_empty_fill && empty_string_fill_) : !undefined_fill_,
            "Missing Zarr chunk cannot supply an explicit string or typed fill");
      cache_.clear(); cached_key_ = cache_key; return;
    }
    if (kind == Kind::Utf8) {
      const auto bytes = next.bytes();
      valid(bytes.size >= 4 && bytes.le32(0) == chunk_elements_, "VLenUTF8 chunk item count differs");
      std::size_t at = 4;
      for (std::size_t i = 0; i < chunk_elements_; ++i) {
        if (!(i & 255)) poll(cancel);
        valid(at <= bytes.size && bytes.size - at >= 4, "Truncated VLenUTF8 string length");
        const auto size = bytes.le32(at); at += 4;
        valid(size <= 4096 && size <= bytes.size - at, "VLenUTF8 string exceeds native size/chunk bound");
        utf8(bytes.sub(at, size).view(), cancel);
        at += size;
      }
      valid(at == bytes.size, "Trailing bytes after VLenUTF8 chunk");
    }
    cache_ = std::move(next); cached_key_ = cache_key;
  }
public:
  Kind kind = Kind::Unsigned;
  std::size_t rank = 0;
  std::array<std::uint64_t, 2> shape{}, chunks{};
  Array(Store &store, std::string prefix, qpx_reader_cancel_v1 cancel)
      : Array(store, std::move(prefix), cancel, false) {}
  Array(Store &store, std::string prefix, qpx_reader_cancel_v1 cancel, [[maybe_unused]] bool allow_scalar_string)
      : store_(store), prefix_(std::move(prefix)) {
#ifdef QPX_ANNDATA_ZARR3
    if (store_.version3) {
      store_.metadata(store_.member(prefix_, ".zarray"), cancel, [&](const json::Tree &tree, const json::Node &root) {
        decode_metadata3(tree, root, allow_scalar_string);
        return 0;
      });
      return;
    }
#endif
    store.metadata(prefix_ + "/.zarray", cancel, [&](const json::Tree &tree, const json::Node &root) {
      tree.keys(root, {"zarr_format", "shape", "chunks", "dtype", "compressor", "filters", "fill_value", "order", "dimension_separator"});
      valid(json::integer(tree.get(root, "zarr_format")) == 2, "Requires Zarr2 array metadata");
      dimensions(tree, tree.get(root, "shape"), tree.get(root, "chunks"));
      const auto dtype = json::string(tree.get(root, "dtype"));
      if (dtype == "|O") kind = Kind::Utf8;
#ifdef QPX_ANNDATA_ZARR3
      else if (dtype == "|b1") { kind = Kind::Boolean; element_bytes_ = 1; }
#endif
      else {
        valid(dtype.size() == 3 && (dtype[0] == '<' || dtype[0] == '>' || dtype[0] == '|'), "Unsupported Zarr numeric dtype");
        big_ = dtype[0] == '>';
        kind = dtype[1] == 'u' ? Kind::Unsigned : dtype[1] == 'i' ? Kind::Signed : Kind::Floating;
        valid(dtype[1] == 'u' || dtype[1] == 'i' || dtype[1] == 'f', "Unsupported Zarr scalar type");
        element_bytes_ = std::size_t(dtype[2] - '0');
        valid((element_bytes_ == 1 || element_bytes_ == 2 || element_bytes_ == 4 || element_bytes_ == 8) &&
                  (kind != Kind::Floating || element_bytes_ == 4 || element_bytes_ == 8) &&
                  (dtype[0] != '|' || element_bytes_ == 1), "Unsupported Zarr scalar precision/endian");
      }
      const auto &filters = tree.get(root, "filters");
      if (kind == Kind::Utf8) {
        valid(filters.kind == json::Kind::Array && filters.children.size() == 1,
              "Object arrays require exactly one VLenUTF8 filter");
        const auto &filter = tree.nodes[filters.children[0]];
        tree.keys(filter, {"id"});
        valid(json::string(tree.get(filter, "id")) == "vlen-utf8", "Arbitrary object codecs are not admitted");
      } else {
        valid(filters.kind == json::Kind::Null || (filters.kind == json::Kind::Array && filters.children.empty()), "Numeric Zarr filters are unsupported");
      }
      codec_ = parse_codec(tree, tree.get(root, "compressor"));
      const auto order = json::string(tree.get(root, "order"));
      valid(order == "C" || order == "F", "Unsupported Zarr chunk order"); fortran_ = order == "F";
      if (const auto *separator = tree.find(root, "dimension_separator")) separator_ = json::string(*separator);
      valid(separator_ == "." || separator_ == "/", "Unsupported Zarr chunk-key separator");
      size_and_fill(tree.get(root, "fill_value"));
      return 0;
    });
  }
  void clear_cache() { cache_.clear(); cached_key_.clear(); }
  void validate_domain(bool counts) const {
    valid(kind != Kind::Utf8 && kind != Kind::Boolean, "Matrix values require a numeric array");
    if (!undefined_fill_) { if (counts) (void)count(fill_); else (void)continuous(fill_); }
  }
  void validate_index_fill() const {
    valid(kind == Kind::Unsigned || kind == Kind::Signed, "Sparse indices require an integer array");
    if (!undefined_fill_) (void)index(fill_);
  }
  Number number(std::uint64_t first, std::uint64_t second, qpx_reader_cancel_v1 cancel) {
    valid(kind != Kind::Utf8 && first < shape[0] && (rank == 1 || second < shape[1]), "Zarr numeric index is outside array bounds");
    const std::array<std::uint64_t, 2> coordinate{first / chunks[0], rank == 2 ? second / chunks[1] : 0};
    load(coordinate, cancel);
    if (!cache_.size) return fill_;
    const auto row = first % chunks[0], column = rank == 2 ? second % chunks[1] : 0;
    const auto linear = rank == 1 ? row : fortran_ ? column * chunks[0] + row : row * chunks[1] + column;
    const auto word = cache_.bytes().number(std::size_t(linear) * element_bytes_, unsigned(element_bytes_), big_);
    Number result; result.kind = kind;
    if (kind == Kind::Boolean) { valid(word <= 1, "Zarr boolean mask byte must be 0 or 1"); result.u = word; }
    else if (kind == Kind::Unsigned) result.u = word;
    else if (kind == Kind::Signed) {
      auto extended = word;
      if (element_bytes_ < 8 && (word & (UINT64_C(1) << (8 * element_bytes_ - 1)))) extended |= UINT64_MAX << (8 * element_bytes_);
      std::memcpy(&result.i, &extended, sizeof(result.i));
    } else if (element_bytes_ == 4) { const auto narrow = std::uint32_t(word); float f; std::memcpy(&f, &narrow, 4); result.f = f; }
    else std::memcpy(&result.f, &word, 8);
    return result;
  }
  Number number(std::uint64_t first, qpx_reader_cancel_v1 cancel) { return number(first, 0, cancel); }
  template<class F> void strings(std::uint64_t first, std::size_t count, std::size_t text_limit,
                                 bool empty_allowed, F &&sink, qpx_reader_cancel_v1 cancel,
                                 bool permit_empty_fill = false) {
    valid(kind == Kind::Utf8 && rank <= 1 && first <= shape[0] && count <= shape[0] - first,
          "String page is outside array bounds");
    std::size_t done = 0;
    while (done < count) {
      poll(cancel); const auto start = first + done;
      load({start / chunks[0], 0}, cancel, permit_empty_fill);
      const auto local = std::size_t(start % chunks[0]);
      const auto take = std::min(count - done, std::size_t(chunks[0]) - local);
      const auto bytes = cache_.bytes(); std::size_t at = 4;
      if (!bytes.size) {
        valid(permit_empty_fill && empty_string_fill_ && empty_allowed, "Missing Zarr string chunk");
        for (std::size_t index = 0; index < take; ++index) { poll(cancel); sink(done + index, std::string_view{}); }
        done += take;
        continue;
      }
      for (std::size_t index = 0; index < local + take; ++index) {
        const auto size = bytes.le32(at); at += 4;
        if (index >= local) {
          const auto value = bytes.sub(at, size).view();
          valid(value.size() <= text_limit && (empty_allowed || !value.empty()), "String ID/name exceeds native field bounds");
          sink(done + index - local, value);
        }
        at += size;
      }
      done += take;
    }
  }
};
} // namespace qpx_zarr
