// SPDX-License-Identifier: AGPL-3.0-only
#include "../format-common/zarr_input.hpp"
#include "format_plugin_profile.hpp"
#include <chrono>
#include <mutex>
#ifdef QPX_ANNDATA_ZARR3
#include <qupathxx/matrix_link_plugin.h>
#endif

static_assert(ZLIB_VERNUM == 0x1320, "Use the admitted paired zlib1.3.2 headers");
#ifndef Z_PREFIX
#error AnnData Zarr needs the frozen prefixed zlib interface
#endif
static_assert(sizeof(qpx_matrix_open_v3) == 96, "Directory matrix ABI3 layout differs");
static_assert(sizeof(qpx_matrix_format_api_v3) == 56, "Directory matrix ABI3 table differs");

namespace {
using namespace qpx_binary;
namespace zarr = qpx_zarr;
namespace json = qpx_native_json;
constexpr std::string_view provider_id = "org.qupathxx.anndata-zarr";
#ifdef QPX_ANNDATA_ZARR3
constexpr std::string_view contract = "anndata-zarr-typed/2";
#else
constexpr std::string_view contract = "anndata-zarr2-typed/1";
#endif
constexpr std::uint64_t maximum_file = UINT64_C(16) * 1024 * 1024 * 1024;
constexpr std::uint64_t maximum_axis = 1000000;
constexpr std::uint64_t maximum_logical = 100000000;
constexpr std::size_t minimum_work = 16u * zarr::mib;
constexpr std::size_t maximum_work = 256u * zarr::mib;
// Nonoverlapping phases reserve: two metadata bytes/4MiB JSON arena pairs
// for selected consolidated agreement; or at most
// three1MiB caches, a replacement1MiB chunk,1MiB+64KiB encoded input,512KiB
// explicitly bounded zlib allocations or at most ~3MiB single-threaded Blosc
// scratch, paths/scalars/sort stack. A Zarr3 shard lookup instead uses at most
// two copies of the1MiB encoded index and two1MiB range tables, freed before
// decoding the selected chunk with a fixed256KiB Zstandard context. Before axis
// calls numeric caches are released; before value calls string caches release.
// At most two string columns can stay hot, with optional 1MiB mask chunks
// and one categorical code chunk for the selected display labels.
// Text is measured first and then written directly to host buffers; no hidden
// full catalog/name page or full dense matrix is retained by this module.
constexpr std::size_t fixed_workspace = 12u * zarr::mib;

bool child(std::string_view path, std::string_view parent) {
  if (path.substr(0, parent.size()) != parent) return false;
  const auto leaf = path.substr(parent.size());
  return !leaf.empty() && leaf.size() <= 256 && leaf != "." && leaf != ".." &&
      leaf.find_first_of("/\\:") == std::string_view::npos;
}
struct Options {
  std::string matrix, observations, features, names, value_domain;
  std::uint32_t value_type = 0;
  bool spatialdata_links = false;
};
Options options(qpx_reader_string_v1 input, qpx_reader_cancel_v1 cancel) {
  require(input.data && input.size && input.size <= 8192, "AnnData Zarr requires explicit bounded interpretation JSON");
  try {
    Arena arena(64u * 1024);
    json::Tree tree({input.data, std::size_t(input.size)}, &arena.memory, cancel, 8, 16, 2);
    const auto &root = tree.root();
    tree.keys(root, {"matrix", "observation_ids", "feature_ids", "feature_names", "domain", "value_domain"
#ifdef QPX_ANNDATA_ZARR3
                     , "spatialdata_links"
#endif
    });
    Options result;
    result.matrix = json::string(tree.get(root, "matrix"));
    result.observations = json::string(tree.get(root, "observation_ids"));
    result.features = json::string(tree.get(root, "feature_ids"));
    result.value_domain = json::string(tree.get(root, "value_domain"));
    if (const auto *names = tree.find(root, "feature_names")) {
      result.names = json::string(*names);
      require(!result.names.empty(), "AnnData feature_names must explicitly select a column");
    }
#ifdef QPX_ANNDATA_ZARR3
    if (const auto *links = tree.find(root, "spatialdata_links")) {
      require(links->kind == json::Kind::Boolean && links->raw == "true", "Set spatialdata_links to true to select linked rows");
      result.spatialdata_links = true;
    }
#endif
    for (const auto *value : {&result.matrix, &result.observations, &result.features, &result.names, &result.value_domain}) utf8(*value, cancel);
    require(result.matrix == "X" || child(result.matrix, "layers/"), "AnnData matrix must explicitly select X or layers/NAME");
    require(child(result.observations, "obs/") && child(result.features, "var/") &&
                (result.names.empty() || child(result.names, "var/")), "AnnData ID/name paths must explicitly select obs/var columns");
    require(!result.value_domain.empty() && result.value_domain.size() <= 128, "AnnData value-domain label exceeds native bounds");
    const auto domain = json::string(tree.get(root, "domain"));
    if (domain == "counts") {
      require(result.value_domain == "raw-counts", "Count matrices require raw-counts value domain");
      result.value_type = QPX_FORMAT_COUNTS_UINT64;
    } else {
      require(domain == "continuous" && result.value_domain != "raw-counts", "AnnData requires explicit counts/continuous domain");
      result.value_type = QPX_FORMAT_CONTINUOUS_FLOAT64;
    }
    return result;
  } catch (const Failure &failure) {
    if (failure.status == QPX_READER_CANCELLED) throw;
    fail(failure.message, QPX_READER_INVALID_REQUEST);
  }
}

void group(zarr::Store &store, const std::string &prefix, qpx_reader_cancel_v1 cancel) {
  store.metadata(store.member(prefix, ".zgroup"), cancel,
      [&](const json::Tree &tree, const json::Node &root) {
        if (store.version3) {
          tree.keys(root, {"zarr_format", "node_type", "attributes", "consolidated_metadata"});
          valid(json::integer(tree.get(root, "zarr_format")) == 3 &&
                    json::string(tree.get(root, "node_type")) == "group", "Requires a Zarr3 group");
        } else {
          tree.keys(root, {"zarr_format"});
          valid(json::integer(tree.get(root, "zarr_format")) == 2, "Requires a Zarr2 group");
        }
        return 0;
      });
}
void encoding(zarr::Store &store, const std::string &prefix, std::string_view type,
              std::string_view version, qpx_reader_cancel_v1 cancel) {
  store.attributes(prefix, cancel,
      [&](const json::Tree &tree, const json::Node &root) {
        valid(json::string(tree.get(root, "encoding-type")) == type &&
                  json::string(tree.get(root, "encoding-version")) == version,
              "Unsupported AnnData element encoding/version");
        return 0;
      });
}
void dataframe(zarr::Store &store, const std::string &name, const std::string &selected,
               const std::string &display, qpx_reader_cancel_v1 cancel,
               const std::array<std::string, 2> *required_columns = nullptr) {
  group(store, name, cancel);
  store.attributes(name, cancel, [&](const json::Tree &tree, const json::Node &root) {
    valid(json::string(tree.get(root, "encoding-type")) == "dataframe" &&
              json::string(tree.get(root, "encoding-version")) == "0.2.0", "Requires dataframe0.2.0 catalog");
    const auto index = json::string(tree.get(root, "_index"));
    valid(child(name + "/" + std::string(index), name + "/") && selected == name + "/" + std::string(index),
          "Explicit catalog path differs from encoded dataframe index");
    bool named = display.empty() || display == selected;
    std::array<bool, 2> found{};
    const auto &columns = tree.array(tree.get(root, "column-order"));
    for (std::size_t position = 0; position < columns.size(); ++position) {
      poll(cancel); const auto column = json::string(tree.nodes[columns[position]]);
      valid(child(name + "/" + std::string(column), name + "/"), "Dataframe column key is unsupported");
      for (std::size_t earlier = 0; earlier < position; ++earlier)
        valid(column != json::string(tree.nodes[columns[earlier]]), "Duplicate dataframe column-order key");
      if (!display.empty() && display == name + "/" + std::string(column)) named = true;
      if (required_columns)
        for (std::size_t i = 0; i < found.size(); ++i) found[i] |= column == (*required_columns)[i];
    }
    valid(named, "Explicit display-name column is absent from dataframe column-order");
    valid(!required_columns || (found[0] && found[1]), "SpatialData linked columns are absent from obs column-order");
    return 0;
  });
}

using Entry = qpx_matrix_sparse_entry_v1;
static_assert(sizeof(Entry) == 16, "Sparse index reservation differs");
struct StringColumn {
  std::unique_ptr<zarr::Array> values, mask, codes;
  std::uint64_t size() const { return codes ? codes->shape[0] : values->shape[0]; }
  void clear_cache() {
    values->clear_cache();
    if (mask) mask->clear_cache();
    if (codes) codes->clear_cache();
  }
  template<class F> void plain_strings(std::uint64_t first, std::size_t count, std::size_t text_limit,
                                       bool empty_allowed, F &&sink, qpx_reader_cancel_v1 cancel) {
    values->strings(first, count, text_limit, empty_allowed || bool(mask),
        [&](std::size_t index, std::string_view item) {
          if (mask && mask->number(first + index, cancel).u) {
            valid(!codes, "AnnData categorical label dictionary contains a missing value");
            valid(empty_allowed, "AnnData required string identifier is missing");
            item = {};
          }
          valid(empty_allowed || !item.empty(), "AnnData required string identifier is empty");
          sink(index, item);
        }, cancel, bool(mask));
  }
  template<class F> void strings(std::uint64_t first, std::size_t count, std::size_t text_limit,
                                 bool empty_allowed, F &&sink, qpx_reader_cancel_v1 cancel) {
    if (!codes) {
      plain_strings(first, count, text_limit, empty_allowed, sink, cancel);
      return;
    }
    for (std::size_t index = 0; index < count; ++index) {
      poll(cancel);
      const auto code = codes->number(first + index, cancel);
      if (code.kind == zarr::Kind::Signed && code.i == -1) {
        valid(empty_allowed, "AnnData required categorical instance ID is missing");
        sink(index, std::string_view{});
        continue;
      }
      valid(code.kind == zarr::Kind::Unsigned || code.i >= 0, "AnnData categorical label code is below -1");
      const auto ordinal = zarr::index(code);
      valid(ordinal < values->shape[0], "AnnData categorical label code is outside its categories");
      plain_strings(ordinal, 1, text_limit, empty_allowed,
                    [&](std::size_t, std::string_view label) { sink(index, label); }, cancel);
    }
  }
};
#ifdef QPX_ANNDATA_ZARR3
constexpr std::size_t max_regions = 4096;
struct LinkColumns {
  std::vector<std::string> regions;
  std::unique_ptr<zarr::Array> codes, instances, instance_codes;
  std::unique_ptr<StringColumn> text_instances;
  std::uint64_t instance_count() const {
    return text_instances ? text_instances->size() : (instance_codes ? instance_codes->shape[0] : instances->shape[0]);
  }
  void clear_cache() {
    codes->clear_cache();
    if (instances) instances->clear_cache();
    if (instance_codes) instance_codes->clear_cache();
    if (text_instances) text_instances->clear_cache();
  }
  zarr::Number instance(std::uint64_t index, qpx_reader_cancel_v1 cancel) {
    if (!instance_codes) return instances->number(index, cancel);
    const auto code = instance_codes->number(index, cancel);
    valid(code.kind == zarr::Kind::Unsigned || code.i >= 0, "SpatialData categorical instance code is missing or negative");
    const auto ordinal = zarr::index(code);
    valid(ordinal < instances->shape[0], "SpatialData categorical instance code is outside its categories");
    return instances->number(ordinal, cancel);
  }
};
#endif
struct Data {
  zarr::Store store;
  Options selected;
  std::unique_ptr<zarr::Array> dense, data, indices, indptr;
  std::unique_ptr<StringColumn> features, observations, names;
  std::unique_ptr<Entry[]> sparse;
#ifdef QPX_ANNDATA_ZARR3
  std::unique_ptr<LinkColumns> links;
#endif
  std::uint64_t feature_count = 0, observation_count = 0, sparse_count = 0;
  std::timed_mutex mutex;

  Data(const std::filesystem::path &path, std::uint64_t file_bytes, std::size_t work,
       Options chosen, qpx_reader_cancel_v1 cancel, bool v3)
      : store(path, file_bytes, cancel, v3), selected(std::move(chosen)) {
    group(store, "", cancel); encoding(store, "", "anndata", "0.1.0", cancel);
#ifdef QPX_ANNDATA_ZARR3
    if (selected.spatialdata_links) read_links(cancel);
    else
#endif
      dataframe(store, "obs", selected.observations, "", cancel);
    dataframe(store, "var", selected.features, selected.names, cancel);
    observations = string_array(selected.observations, cancel);
    features = string_array(selected.features, cancel);
    observation_count = observations->size(); feature_count = features->size();
    valid(feature_count && observation_count && feature_count <= maximum_axis && observation_count <= maximum_axis,
          "AnnData matrix exceeds selected axis limits");
#ifdef QPX_ANNDATA_ZARR3
    if (links)
      valid(links->codes->shape[0] == observation_count && links->instance_count() == observation_count,
            "SpatialData linked column lengths differ from the observation axis");
#endif
    if (!selected.names.empty()) {
      names = string_array(selected.names, cancel, true);
      valid(names->size() == feature_count, "Display-name column differs from feature catalog");
    }
    if (selected.matrix != "X") { group(store, "layers", cancel); encoding(store, "layers", "dict", "0.1.0", cancel); }
    std::string kind;
    std::array<std::uint64_t, 2> shape{};
    store.attributes(selected.matrix, cancel, [&](const json::Tree &tree, const json::Node &root) {
      kind = json::string(tree.get(root, "encoding-type"));
      const auto version = json::string(tree.get(root, "encoding-version"));
      if (kind == "array") valid(version == "0.2.0", "Requires dense array0.2.0");
      else {
        valid((kind == "csr_matrix" || kind == "csc_matrix") && version == "0.1.0", "Unsupported matrix encoding/version");
        const auto &dims = tree.array(tree.get(root, "shape"));
        valid(dims.size() == 2, "Sparse AnnData shape must have two dimensions");
        shape = {json::integer(tree.nodes[dims[0]]), json::integer(tree.nodes[dims[1]])};
      }
      return 0;
    });
    const bool counts = selected.value_type == QPX_FORMAT_COUNTS_UINT64;
    if (kind == "array") {
      valid(feature_count <= maximum_logical / observation_count, "AnnData dense matrix exceeds logical-cell limit");
      valid(!store.exists(selected.matrix + "/.zgroup", cancel), "Dense matrix cannot also be a group");
      dense = std::make_unique<zarr::Array>(store, selected.matrix, cancel);
      valid(dense->rank == 2 && dense->shape[0] == observation_count && dense->shape[1] == feature_count,
            "Dense matrix shape differs from obs/var catalogs");
      dense->validate_domain(counts);
    } else {
      group(store, selected.matrix, cancel);
      valid(!store.exists(selected.matrix + "/.zarray", cancel) && shape[0] == observation_count && shape[1] == feature_count,
            "Sparse matrix shape/storage differs from catalogs");
      data = numeric_vector(selected.matrix + "/data", cancel);
      indices = numeric_vector(selected.matrix + "/indices", cancel);
      indptr = numeric_vector(selected.matrix + "/indptr", cancel);
      data->validate_domain(counts); indices->validate_index_fill(); indptr->validate_index_fill();
      sparse_count = data->shape[0];
      const auto major = kind == "csr_matrix" ? observation_count : feature_count;
      const auto minor = kind == "csr_matrix" ? feature_count : observation_count;
      valid(indices->shape[0] == sparse_count && indptr->shape[0] == major + 1 && sparse_count <= feature_count * observation_count,
            "Sparse data/indices/indptr lengths differ");
      require(sparse_count <= (work - fixed_workspace) / sizeof(Entry), "Sparse coordinate index exceeds provider work allowance");
      if (sparse_count) sparse.reset(new Entry[std::size_t(sparse_count)]);
      std::uint64_t written = 0;
      valid(zarr::index(indptr->number(0, cancel)) == 0, "Sparse indptr must start at zero");
      for (std::uint64_t column = 0; column < major; ++column) {
        poll(cancel);
        const auto end = zarr::index(indptr->number(column + 1, cancel));
        valid(end >= written && end <= sparse_count, "Sparse indptr is decreasing or outside data");
        for (; written < end; ++written) {
          if (!(written & 1023)) poll(cancel);
          const auto at = zarr::index(indices->number(written, cancel));
          valid(at < minor, "Sparse coordinate index is outside matrix shape");
          auto &entry = sparse[std::size_t(written)];
          entry.linear = kind == "csr_matrix" ? column * feature_count + at : at * feature_count + column;
          const auto number = data->number(written, cancel);
          if (counts) entry.value_bits = zarr::count(number);
          else { const auto real = zarr::continuous(number); std::memcpy(&entry.value_bits, &real, sizeof(real)); }
        }
      }
      valid(written == sparse_count, "Sparse indptr does not end at data length");
      data->clear_cache(); indices->clear_cache(); indptr->clear_cache();
      if (sparse_count > 1) {
        std::size_t comparisons = 0;
        std::sort(sparse.get(), sparse.get() + std::size_t(sparse_count), [&](const Entry &a, const Entry &b) {
          if (!(comparisons++ & 4095)) poll(cancel);
          return a.linear < b.linear;
        });
      }
      for (std::uint64_t at = 1; at < sparse_count; ++at) {
        if (!(at & 4095)) poll(cancel);
        valid(sparse[std::size_t(at - 1)].linear != sparse[std::size_t(at)].linear, "Duplicate sparse coordinates are not summed");
      }
    }
    poll(cancel);
  }
  std::unique_ptr<StringColumn> string_array(const std::string &path, qpx_reader_cancel_v1 cancel,
                                             [[maybe_unused]] bool display_labels = false) {
    enum class Encoding { Plain, Nullable, Categorical };
    const auto layout = store.attributes(path, cancel, [&](const json::Tree &tree, const json::Node &root) {
      const auto type = json::string(tree.get(root, "encoding-type"));
      const auto version = json::string(tree.get(root, "encoding-version"));
#ifdef QPX_ANNDATA_ZARR3
      if (type == "nullable-string-array" && version == "0.1.0") {
        if (const auto *na = tree.find(root, "na-value")) (void)json::string(*na);
        return Encoding::Nullable;
      }
      if (display_labels && type == "categorical" && version == "0.2.0") {
        valid(tree.get(root, "ordered").kind == json::Kind::Boolean, "AnnData categorical labels require a boolean ordered field");
        return Encoding::Categorical;
      }
#endif
      valid(type == "string-array" && version == "0.2.0", "Unsupported AnnData element encoding/version");
      return Encoding::Plain;
    });
    if (layout == Encoding::Categorical) {
      group(store, path, cancel);
      auto result = string_array(path + "/categories", cancel);
      valid(result->size() <= maximum_axis, "AnnData categorical label dictionary exceeds axis limits");
      encoding(store, path + "/codes", "array", "0.2.0", cancel);
      result->codes = std::make_unique<zarr::Array>(store, path + "/codes", cancel);
      valid(result->codes->rank == 1 && (result->codes->kind == zarr::Kind::Signed || result->codes->kind == zarr::Kind::Unsigned),
            "AnnData categorical label codes require a one-dimensional integer array");
      return result;
    }
    const bool nullable = layout == Encoding::Nullable;
    auto result = std::make_unique<StringColumn>();
    if (nullable) {
      group(store, path, cancel);
      encoding(store, path + "/values", "string-array", "0.2.0", cancel);
      encoding(store, path + "/mask", "array", "0.2.0", cancel);
      result->mask = std::make_unique<zarr::Array>(store, path + "/mask", cancel);
    }
    result->values = std::make_unique<zarr::Array>(store, nullable ? path + "/values" : path, cancel);
    valid(result->values->kind == zarr::Kind::Utf8 && result->values->rank == 1,
          "Catalog requires a VLenUTF8 string-array");
    if (nullable)
      valid(result->mask->kind == zarr::Kind::Boolean && result->mask->rank == 1 &&
                result->mask->shape[0] == result->size(), "AnnData nullable string mask must be boolean with matching shape");
    return result;
  }
  std::unique_ptr<zarr::Array> numeric_vector(const std::string &path, qpx_reader_cancel_v1 cancel) {
    // AnnData's sparse writer creates these internal vector arrays directly;
    // their standalone encoding attrs are optional, unlike X and catalogs.
    if (store.version3 || store.exists(path + "/.zattrs", cancel))
      store.attributes(path, cancel, [&](const json::Tree &tree, const json::Node &root) {
        if (!store.version3 || tree.find(root, "encoding-type") || tree.find(root, "encoding-version"))
          valid(json::string(tree.get(root, "encoding-type")) == "array" &&
                    json::string(tree.get(root, "encoding-version")) == "0.2.0", "Unsupported numeric vector encoding");
        return 0;
      });
    auto result = std::make_unique<zarr::Array>(store, path, cancel);
    valid(result->kind != zarr::Kind::Utf8 && result->kind != zarr::Kind::Boolean && result->rank == 1,
          "Sparse storage requires numeric vectors"); return result;
  }
#ifdef QPX_ANNDATA_ZARR3
  void read_links(qpx_reader_cancel_v1 cancel) {
    require(store.version3, "SpatialData linked rows require table 0.2 in Zarr3");
    std::array<std::string, 2> columns;
    std::vector<std::string> declared;
    bool single_region = false;
    store.attributes("", cancel, [&](const json::Tree &tree, const json::Node &root) {
      valid(json::string(tree.get(root, "spatialdata-encoding-type")) == "ngff:regions_table" &&
                json::string(tree.get(root, "version")) == "0.2", "Requires SpatialData linked table 0.2");
      columns = {std::string(json::string(tree.get(root, "region_key"))),
                 std::string(json::string(tree.get(root, "instance_key")))};
      valid(child("obs/" + columns[0], "obs/") && child("obs/" + columns[1], "obs/") && columns[0] != columns[1],
            "SpatialData table needs distinct bounded region and instance columns");
      const auto &regions = tree.get(root, "region");
      const auto add = [&](const json::Node &node) {
        const auto name = json::string(node);
        valid(!name.empty() && name.size() <= QPX_MATRIX_LINK_REGION_BYTES_V1, "SpatialData region name exceeds bounds");
        declared.emplace_back(name);
      };
      single_region = regions.kind == json::Kind::String;
      if (single_region) add(regions);
      else {
        const auto &names = tree.array(regions);
        valid(!names.empty() && names.size() <= max_regions, "SpatialData declared region count exceeds bounds");
        for (const auto i : names) { poll(cancel); add(tree.nodes[i]); }
      }
      return 0;
    });
    const std::string mirror = "uns/spatialdata_attrs";
    group(store, "uns", cancel);
    encoding(store, "uns", "dict", "0.1.0", cancel);
    group(store, mirror, cancel);
    encoding(store, mirror, "dict", "0.1.0", cancel);
    const auto verify_mirror = [&](const std::string &key, const auto &expected, bool scalar) {
      const auto path = mirror + "/" + key;
      encoding(store, path, scalar ? "string" : "string-array", "0.2.0", cancel);
      zarr::Array copy(store, path, cancel, scalar);
      valid(copy.kind == zarr::Kind::Utf8 && copy.rank == (scalar ? 0 : 1) && copy.shape[0] == expected.size(),
            "SpatialData table declares different linked keys or regions in uns");
      copy.strings(0, expected.size(), QPX_MATRIX_LINK_REGION_BYTES_V1, false,
          [&](std::size_t i, std::string_view name) {
            valid(name == expected[i], "SpatialData table declares different linked keys or regions in uns");
          }, cancel);
    };
    verify_mirror("region_key", std::array<std::string_view, 1>{columns[0]}, true);
    verify_mirror("instance_key", std::array<std::string_view, 1>{columns[1]}, true);
    verify_mirror("region", declared, single_region);
    std::sort(declared.begin(), declared.end());
    valid(std::adjacent_find(declared.begin(), declared.end()) == declared.end(), "Duplicate SpatialData declared region");
    dataframe(store, "obs", selected.observations, "", cancel, &columns);
    const auto region = "obs/" + columns[0], instance = "obs/" + columns[1];
    group(store, region, cancel);
    encoding(store, region, "categorical", "0.2.0", cancel);
    encoding(store, region + "/codes", "array", "0.2.0", cancel);
    const auto instance_type = store.attributes(instance, cancel, [&](const json::Tree &tree, const json::Node &root) {
      const auto type = json::string(tree.get(root, "encoding-type"));
      const auto version = json::string(tree.get(root, "encoding-version"));
      valid(((type == "array" || type == "categorical" || type == "string-array") && version == "0.2.0") ||
                (type == "nullable-string-array" && version == "0.1.0"), "Unsupported SpatialData instance encoding");
      if (type == "categorical")
        valid(tree.get(root, "ordered").kind == json::Kind::Boolean, "SpatialData categorical instances require a boolean ordered field");
      return std::string(type);
    });
    const bool categorical = instance_type == "categorical";
    const auto dictionary_path = instance + "/categories";
    const bool text = instance_type == "string-array" || instance_type == "nullable-string-array" ||
        (categorical && store.attributes(dictionary_path, cancel, [](const json::Tree &tree, const json::Node &root) {
          const auto type = json::string(tree.get(root, "encoding-type"));
          return type == "string-array" || type == "nullable-string-array";
        }));
    links = std::make_unique<LinkColumns>();
    links->codes = std::make_unique<zarr::Array>(store, region + "/codes", cancel);
    if (text) links->text_instances = string_array(instance, cancel, categorical);
    else if (categorical) {
      group(store, instance, cancel);
      encoding(store, instance + "/codes", "array", "0.2.0", cancel);
      encoding(store, dictionary_path, "array", "0.2.0", cancel);
      links->instance_codes = std::make_unique<zarr::Array>(store, instance + "/codes", cancel);
    }
    if (!text) links->instances = std::make_unique<zarr::Array>(store, categorical ? dictionary_path : instance, cancel);
    if (categorical && !text)
      valid(links->instances->shape[0] <= maximum_axis, "SpatialData categorical instance dictionary exceeds axis limits");
    for (const auto* row : {links->codes.get(), links->instances.get(), links->instance_codes.get()})
      if (row)
        valid(row->rank == 1 && (row->kind == zarr::Kind::Signed || row->kind == zarr::Kind::Unsigned),
              "SpatialData link columns require one-dimensional integer arrays");
    auto categories = string_array(region + "/categories", cancel);
    valid(categories->size() && categories->size() <= declared.size(), "SpatialData region category count exceeds declarations");
    links->regions.reserve(std::size_t(categories->size()));
    std::vector<bool> seen(declared.size());
    categories->strings(0, std::size_t(categories->size()), QPX_MATRIX_LINK_REGION_BYTES_V1, false,
        [&](std::size_t, std::string_view name) {
          const auto at = std::lower_bound(declared.begin(), declared.end(), name);
          valid(at != declared.end() && *at == name, "SpatialData category names an undeclared region");
          const auto index = std::size_t(at - declared.begin());
          valid(!seen[index], "Duplicate SpatialData categorical region");
          seen[index] = true;
          links->regions.emplace_back(name);
        }, cancel);
  }
#endif
  void clear_strings() { features->clear_cache(); observations->clear_cache(); if (names) names->clear_cache(); }
  void clear_numbers() {
    if (dense) dense->clear_cache();
    if (data) data->clear_cache(); if (indices) indices->clear_cache(); if (indptr) indptr->clear_cache();
  }
};

Data &handle(void *value) { require(value != nullptr, "AnnData Zarr handle is null"); return *static_cast<Data *>(value); }
std::unique_lock<std::timed_mutex> lock(Data &data, qpx_reader_cancel_v1 cancel) {
  std::unique_lock<std::timed_mutex> result(data.mutex, std::defer_lock);
  while (!result.try_lock_for(std::chrono::milliseconds(10))) poll(cancel);
  poll(cancel); return result;
}
std::uint64_t page(std::uint64_t first, std::uint64_t count, std::uint64_t total, std::uint64_t maximum) {
  require(first <= total && count && count <= maximum, "AnnData page exceeds source range/bounded allowance");
  return std::min(count, total - first);
}
qpx_reader_status_v1 too_small(qpx_reader_text_v1 *error, const char *message) {
  if (error) text(*error, message); return QPX_READER_BUFFER_TOO_SMALL;
}
qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1 *output, qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    require(output && output->struct_size >= sizeof(*output), "AnnData descriptor structure is too small");
    output->abi_version = QPX_MATRIX_ABI_V4; output->domain = QPX_FORMAT_MATRIX; output->reserved = 0;
    const std::array<std::pair<qpx_reader_text_v1 *, std::string_view>, 6> fields{{
        {&output->provider_id, provider_id}, {&output->format_id, "anndata-zarr"},
        {&output->display_name, "AnnData Zarr typed expression matrix"},
        {&output->version, QPX_FORMAT_PLUGIN_PROVIDER_VERSION},
        {&output->contract, contract}, {&output->profile, QPX_FORMAT_PLUGIN_PROFILE_ID}}};
    bool complete = true;
    for (const auto &field : fields) {
      require(!field.first->capacity || field.first->data, "AnnData descriptor text pointer is null");
      field.first->size = field.second.size();
      complete = field.first->capacity >= field.second.size() && complete;
    }
    if (!complete) return too_small(error, "AnnData descriptor buffers are too small");
    for (const auto &field : fields) (void)text(*field.first, field.second);
    return QPX_READER_OK;
  });
}
qpx_reader_status_v1 QPX_FORMAT_CALL open(const qpx_matrix_open_v3 *request, void **output,
                                         qpx_reader_text_v1 *error) noexcept {
  if (output) *output = nullptr;
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    require(request && output && request->struct_size >= sizeof(*request) && !request->reserved,
            "AnnData store open structure/output is invalid");
    require(request->work_bytes >= minimum_work && request->work_bytes <= maximum_work &&
                request->file_bytes && request->file_bytes <= maximum_file &&
                request->total_bytes && request->total_bytes <= maximum_file,
            "AnnData store work/file/total limits exceed admitted bounds");
    require(request->path.data && request->path.size && request->path.size <= 4096 &&
                request->primary_key.data && (request->primary_key.size == 7 || request->primary_key.size == 9),
            "AnnData store path/primary metadata key is absent or too long");
    const std::string_view path(request->path.data, std::size_t(request->path.size));
    const std::string_view primary(request->primary_key.data, std::size_t(request->primary_key.size));
#ifdef QPX_ANNDATA_ZARR3
    const bool version3 = primary == "zarr.json";
#else
    const bool version3 = false;
#endif
    require(primary == ".zattrs" || version3, "AnnData primary metadata must explicitly select a supported Zarr metadata key");
    utf8(path, request->cancel);
    auto selected = options(request->options, request->cancel);
    auto result = std::make_unique<Data>(std::filesystem::u8path(path), std::min(request->file_bytes, request->total_bytes),
                                        std::size_t(request->work_bytes), std::move(selected), request->cancel, version3);
    poll(request->cancel); *output = result.release(); return QPX_READER_OK;
  });
}
void QPX_FORMAT_CALL destroy(void *value) noexcept { delete static_cast<Data *>(value); }
qpx_reader_status_v1 QPX_FORMAT_CALL metadata(void *value, qpx_matrix_metadata_v2 *output,
                                             qpx_reader_cancel_v1 cancel, qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    auto &data = handle(value); auto guard = lock(data, cancel);
    require(output && output->struct_size >= sizeof(*output) && (!output->value_domain.capacity || output->value_domain.data),
            "AnnData metadata structure/text buffer is invalid");
    output->value_type = data.selected.value_type; output->features = data.feature_count; output->observations = data.observation_count;
    output->reserved[0] = output->reserved[1] = 0;
    return text(output->value_domain, data.selected.value_domain) ? QPX_READER_OK : too_small(error, "AnnData value-domain buffer is too small");
  });
}
qpx_reader_status_v1 QPX_FORMAT_CALL axis(void *value, const qpx_matrix_axis_request_v1 *request,
                                        qpx_matrix_axis_buffer_v1 *output, qpx_reader_cancel_v1 cancel,
                                        qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    auto &data = handle(value); auto guard = lock(data, cancel);
    require(output && output->struct_size >= sizeof(*output), "AnnData axis output structure is too small");
    output->written = 0; output->text.size = 0;
    require(request && request->struct_size >= sizeof(*request) && !output->reserved &&
                (request->axis == QPX_FORMAT_FEATURE_AXIS || request->axis == QPX_FORMAT_OBSERVATION_AXIS) &&
                (!output->capacity || output->rows) && (!output->text.capacity || output->text.data),
            "AnnData axis request/buffer/reserved field is invalid");
    const bool feature = request->axis == QPX_FORMAT_FEATURE_AXIS;
    const auto count = page(request->first, request->count, feature ? data.feature_count : data.observation_count, 256);
    auto &ids = feature ? *data.features : *data.observations;
    const bool named = feature && data.names;
    data.clear_numbers();
    if (feature) data.observations->clear_cache();
    else { data.features->clear_cache(); if (data.names) data.names->clear_cache(); }
    std::uint64_t bytes = 0;
    ids.strings(request->first, std::size_t(count), 256, false,
                [&](std::size_t, std::string_view text) { bytes += text.size(); }, cancel);
    if (named) data.names->strings(request->first, std::size_t(count), 4096, true,
                                   [&](std::size_t, std::string_view text) { bytes += text.size(); }, cancel);
    if (output->capacity < count || output->text.capacity < bytes) {
      output->written = count; output->text.size = bytes; return too_small(error, "AnnData axis host buffers are too small");
    }
    std::uint64_t offset = 0;
    ids.strings(request->first, std::size_t(count), 256, false, [&](std::size_t index, std::string_view text) {
      output->rows[index] = {request->first + index, offset, text.size(), 0, 0};
      if (!text.empty()) std::memcpy(output->text.data + offset, text.data(), text.size()); offset += text.size();
    }, cancel);
    if (named) data.names->strings(request->first, std::size_t(count), 4096, true, [&](std::size_t index, std::string_view text) {
      output->rows[index].name_offset = offset; output->rows[index].name_size = text.size();
      if (!text.empty()) std::memcpy(output->text.data + offset, text.data(), text.size()); offset += text.size();
    }, cancel);
    poll(cancel); output->written = count; output->text.size = bytes; return QPX_READER_OK;
  });
}
qpx_reader_status_v1 QPX_FORMAT_CALL values(void *value, const qpx_matrix_values_request_v1 *request,
                                          qpx_matrix_values_buffer_v2 *output, qpx_reader_cancel_v1 cancel,
                                          qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    auto &data = handle(value); auto guard = lock(data, cancel);
    require(output && output->struct_size >= sizeof(*output), "AnnData values output structure is too small");
    output->written = 0;
    require(request && request->struct_size >= sizeof(*request) && !request->reserved && !output->reserved &&
                output->value_type == data.selected.value_type, "AnnData values request/domain/reserved field is invalid");
    const bool counts = data.selected.value_type == QPX_FORMAT_COUNTS_UINT64;
    require(counts ? (!output->continuous && (!output->capacity || output->counts))
                   : (!output->counts && (!output->capacity || output->continuous)), "AnnData value pointers differ from selected domain");
    const auto count = page(request->first, request->count, data.feature_count * data.observation_count, 4096);
    if (output->capacity < count) { output->written = count; return too_small(error, "AnnData value host buffer is too small"); }
    data.clear_strings();
    if (data.dense) {
      for (std::uint64_t at = 0; at < count; ++at) {
        if (!(at & 255)) poll(cancel);
        const auto linear = request->first + at;
        const auto number = data.dense->number(linear / data.feature_count, linear % data.feature_count, cancel);
        if (counts) output->counts[at] = zarr::count(number); else output->continuous[at] = zarr::continuous(number);
      }
    } else {
      if (count) {
        if (counts) std::fill_n(output->counts, std::size_t(count), std::uint64_t(0));
        else std::fill_n(output->continuous, std::size_t(count), 0.);
      }
      if (data.sparse_count) {
        const auto begin = data.sparse.get(), end = begin + std::size_t(data.sparse_count);
        auto entry = std::lower_bound(begin, end, request->first, [](const Entry &entry, std::uint64_t first) { return entry.linear < first; });
        for (; entry != end && entry->linear < request->first + count; ++entry) {
          poll(cancel); const auto at = entry->linear - request->first;
          if (counts) output->counts[at] = entry->value_bits;
          else std::memcpy(output->continuous + at, &entry->value_bits, sizeof(double));
        }
      }
    }
    poll(cancel); output->written = count; return QPX_READER_OK;
  });
}

qpx_reader_status_v1 QPX_FORMAT_CALL sparse_metadata(void *value, qpx_matrix_sparse_metadata_v1 *output,
    qpx_reader_cancel_v1 cancel, qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    const auto &data = handle(value);
    poll(cancel);
    require(output && output->struct_size >= sizeof(*output) && !output->reserved,
            "AnnData sparse metadata structure is invalid");
    output->sparse = data.dense ? 0 : 1;
    output->entries = data.sparse_count;
    return QPX_READER_OK;
  });
}

qpx_reader_status_v1 QPX_FORMAT_CALL sparse_values(void *value, const qpx_matrix_values_request_v1 *request,
    qpx_matrix_sparse_buffer_v1 *output, qpx_reader_cancel_v1 cancel, qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    const auto &data = handle(value);
    require(output && output->struct_size >= sizeof(*output), "AnnData sparse output structure is invalid");
    output->written = 0;
    require(!data.dense && request && request->struct_size >= sizeof(*request) && !request->reserved &&
                !output->reserved && (!output->capacity || output->entries), "AnnData sparse page request is invalid");
    const auto count = page(request->first, request->count, data.sparse_count, 4096);
    if (output->capacity < count) {
      output->written = count;
      return too_small(error, "AnnData sparse host buffer is too small");
    }
    for (std::uint64_t i = 0; i < count; ++i) {
      if (!(i & 255)) poll(cancel);
      output->entries[i] = data.sparse[std::size_t(request->first + i)];
    }
    poll(cancel); output->written = count; return QPX_READER_OK;
  });
}
#ifdef QPX_ANNDATA_ZARR3
template<bool text_supported>
qpx_reader_status_v1 QPX_FORMAT_CALL link_page(void *value, const qpx_matrix_values_request_v1 *request,
    qpx_matrix_link_buffer_v1 *output, qpx_reader_cancel_v1 cancel, qpx_reader_text_v1 *error) noexcept {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    auto &data = handle(value); auto guard = lock(data, cancel);
    require(output && output->struct_size >= sizeof(*output), "AnnData link output structure is invalid");
    output->written = 0; output->text.size = 0;
    require(request && request->struct_size >= sizeof(*request) && !request->reserved && !output->reserved &&
                (!output->capacity || output->rows) && (!output->text.capacity || output->text.data),
            "AnnData link page request or buffer is invalid");
    if (!data.links) fail("SpatialData linked rows must be explicitly selected at open", QPX_READER_UNSUPPORTED);
    const auto count = page(request->first, request->count, data.observation_count, QPX_MATRIX_LINK_PAGE_V1);
    data.clear_strings(); data.clear_numbers();
    auto &links = *data.links;
    if (links.text_instances && !text_supported)
      fail("SpatialData string instances require the version 2 link extension", QPX_READER_UNSUPPORTED);
    struct Clear {
      LinkColumns &links;
      ~Clear() { links.clear_cache(); }
    } clear{links};
    std::array<qpx_matrix_link_v1, QPX_MATRIX_LINK_PAGE_V1> rows{};
    std::array<std::string_view, QPX_MATRIX_LINK_PAGE_V1> names{};
    std::array<std::string, QPX_MATRIX_LINK_PAGE_V1> instances{};
    if (links.text_instances)
      links.text_instances->strings(request->first, std::size_t(count), QPX_MATRIX_LINK_INSTANCE_BYTES_V2, false,
          [&](std::size_t i, std::string_view instance) { instances[i] = instance; }, cancel);
    std::uint64_t bytes = 0;
    for (std::size_t i = 0; i < count; ++i) {
      poll(cancel);
      const auto index = request->first + i;
      const auto code = zarr::index(links.codes->number(index, cancel));
      valid(code < links.regions.size(), "SpatialData categorical region code is outside its categories");
      std::uint32_t type = QPX_MATRIX_LINK_UTF8_V2;
      std::uint64_t bits = instances[i].size();
      if (!links.text_instances) {
        const auto instance = links.instance(index, cancel);
        type = instance.kind == zarr::Kind::Unsigned ? QPX_MATRIX_LINK_UNSIGNED_V1 : QPX_MATRIX_LINK_SIGNED_V1;
        bits = instance.kind == zarr::Kind::Unsigned ? instance.u : std::uint64_t(instance.i);
      }
      names[i] = links.regions[std::size_t(code)];
      rows[i] = {index, bytes, names[i].size(), bits, type, 0};
      bytes += names[i].size() + instances[i].size();
    }
    poll(cancel);
    output->written = count; output->text.size = bytes;
    if (output->capacity < count || output->text.capacity < bytes)
      return too_small(error, "AnnData link host buffers are too small");
    for (std::size_t i = 0; i < count; ++i) {
      output->rows[i] = rows[i];
      std::memcpy(output->text.data + rows[i].region_offset, names[i].data(), names[i].size());
      if (!instances[i].empty())
        std::memcpy(output->text.data + rows[i].region_offset + names[i].size(), instances[i].data(), instances[i].size());
    }
    return QPX_READER_OK;
  });
}
#endif
} // namespace

extern "C" QPX_MATRIX_SPARSE_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_matrix_format_entry_v4(std::uint32_t requested, qpx_matrix_format_api_v4 *output,
                           qpx_reader_text_v1 *error) {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    require(requested == QPX_MATRIX_ABI_V4 && output && output->struct_size >= sizeof(*output),
            "AnnData Zarr requires the separately negotiated sparse matrix ABI4");
    *output = {sizeof(*output), QPX_MATRIX_ABI_V4,
        {sizeof(qpx_matrix_format_api_v3), QPX_MATRIX_ABI_V3, describe, open, destroy, metadata, axis, values},
        sparse_metadata, sparse_values};
    return QPX_READER_OK;
  });
}
#ifdef QPX_ANNDATA_ZARR3
extern "C" __declspec(dllexport) qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_matrix_link_entry_v1(std::uint32_t requested, qpx_matrix_link_api_v1 *output, qpx_reader_text_v1 *error) {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    require(requested == QPX_MATRIX_LINK_ABI_V1 && output && output->struct_size >= sizeof(*output),
            "AnnData Zarr link extension ABI is unsupported");
    *output = {sizeof(*output), QPX_MATRIX_LINK_ABI_V1, link_page<false>};
    return QPX_READER_OK;
  });
}
extern "C" __declspec(dllexport) qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_matrix_link_entry_v2(std::uint32_t requested, qpx_matrix_link_api_v1 *output, qpx_reader_text_v1 *error) {
  return boundary(error, [&]() -> qpx_reader_status_v1 {
    require(requested == QPX_MATRIX_LINK_ABI_V2 && output && output->struct_size >= sizeof(*output),
            "AnnData Zarr link extension ABI is unsupported");
    *output = {sizeof(*output), QPX_MATRIX_LINK_ABI_V2, link_page<true>};
    return QPX_READER_OK;
  });
}
#endif
