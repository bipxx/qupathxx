#include "qupathxx/qupath_project.hpp"
#include "qupath_saved_data.hpp"
#include "qupathxx/raw_image.hpp"
#include "qupathxx/source_identity.hpp"
#include "reader_file_guard.hpp"
#include "reader_registry.hpp"
#include "reader_plugin.hpp"
#include "format_import_internal.hpp"
#include "annotation_format_registry.hpp"
#include "atomic_export.hpp"
#include "filesystem_access.hpp"
#include "utf8_text.hpp"
#include "ascii_case.hpp"
#include "sha256.hpp"
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <mutex>
#include <set>
#if defined(QUPATHXX_HAS_PROJECT) && defined(QUPATHXX_HAS_INTERCHANGE)
#include "strict_json.hpp"
#include "qupath_axis_calibration.hpp"
#include "qupath_class_wire.hpp"
#include "class_registry.hpp"
#endif
namespace qpx {
namespace fs=std::filesystem;
namespace {
bool same(const FileVersion& a,const FileVersion& b) {
    return a.identity_scheme==b.identity_scheme && a.identity==b.identity && a.bytes==b.bytes &&
        a.stamp_scheme==b.stamp_scheme && a.modified_token==b.modified_token && a.change_token==b.change_token;
}
void check_cancel(const std::atomic<bool>* flag) {if(flag && flag->load()) throw std::runtime_error("QuPath import cancelled");}
}
struct QuPathProjectPreview::Impl {
    std::string path;std::vector<QuPathProjectImage> images;std::vector<InterchangeIssue> issues;
    std::shared_ptr<Project> project=std::make_shared<Project>();
    std::map<std::string,FileVersion> files;std::vector<std::string> missing;
    std::map<std::string,std::string> reader_bindings;
    std::vector<detail::FormatImportImageGuard> reader_guards;
    mutable std::mutex mutex;bool consumed=false;
    void record(const std::string& path,const FileVersion& version) {
        const auto old=files.find(path);if(old!=files.end() && !same(old->second,version)) throw std::runtime_error("QuPath import input changed: "+path);
        files.insert_or_assign(path,version);
    }
    void observe(const std::string& path,const FileVersion* expected=nullptr) {
        detail::ReaderFileGuard guard(path);const auto version=guard.version();
        if(expected && !same(*version,*expected)) throw std::runtime_error("QuPath import source changed: "+path);
        record(path,*version);guard.verify();
    }
    bool exists(const std::string& path) {
        if(fs::exists(detail::access_path(fs::u8path(path)))) return true;
        missing.push_back(path);return false;
    }
    std::string read(const std::string& path,std::size_t limit,const std::atomic<bool>* cancelled) {
        detail::ReaderFileGuard guard(path);const auto version=guard.version();
        if(version->bytes>limit) throw std::length_error("QuPath import metadata exceeds byte limit");
        std::ifstream stream(detail::access_path(fs::u8path(path)),std::ios::binary);
        if(!stream) throw std::runtime_error("cannot read QuPath import input: "+path);
        std::string out;out.resize(std::size_t(version->bytes));
        for(std::size_t offset=0;offset<out.size();) {
            check_cancel(cancelled);const auto n=std::min<std::size_t>(65536,out.size()-offset);
            if(!stream.read(out.data()+offset,std::streamsize(n))) throw std::runtime_error("incomplete QuPath import input");offset+=n;
        }
        guard.verify();record(path,*version);return out;
    }
    void verify(const std::atomic<bool>* cancelled) const {
        for(const auto& [path,version]:files) {check_cancel(cancelled);detail::ReaderFileGuard guard(path);if(!same(*guard.version(),version)) throw std::runtime_error("QuPath import input changed since review: "+path);guard.verify();}
        for(const auto& path:missing) if(fs::exists(detail::access_path(fs::u8path(path)))) throw std::runtime_error("QuPath import input appeared since review: "+path);
        for(const auto& guard:reader_guards) guard.verify(cancelled);
    }
    void protect_output(const std::string& output,const std::atomic<bool>* cancelled) const {
        for(const auto& [path,version]:files) {
            check_cancel(cancelled);
            detail::guard_file_output(path,version.identity,output);
        }
        for(const auto& path:missing) {
            check_cancel(cancelled);
            detail::guard_file_output(path,"",output);
        }
        for(const auto& guard:reader_guards) guard.protect(output);
    }
    void issue(std::string code,std::string message,std::size_t count=1) {issues.push_back({std::move(code),std::move(message),count});}
};
const std::string& QuPathProjectPreview::source_path() const {return impl_->path;}
const std::vector<QuPathProjectImage>& QuPathProjectPreview::images() const {return impl_->images;}
const std::vector<InterchangeIssue>& QuPathProjectPreview::issues() const {return impl_->issues;}
std::string QuPathProjectPreview::observed_inputs_sha256() const {
    Sha256 digest;
    const auto text=[&](const std::string& value){digest.integer(value.size());digest.update(value.data(),value.size());};
    text("qpx.qupath-project-observed-inputs/1");
    digest.integer(impl_->files.size());
    for(const auto& [path,version]:impl_->files) {
        text(path);text(version.identity_scheme);text(version.identity);digest.integer(version.bytes);
        text(version.stamp_scheme);text(version.modified_token);text(version.change_token);
    }
    digest.integer(impl_->missing.size());
    for(const auto& path:impl_->missing)text(path);
    if(!impl_->reader_bindings.empty()) {
        text("reader_bindings");digest.integer(impl_->reader_bindings.size());
        for(const auto& [id,binding]:impl_->reader_bindings) {text(id);text(binding);}
    }
    return digest.finish();
}
bool QuPathProjectPreview::consumed() const {std::lock_guard<std::mutex> lock(impl_->mutex);return impl_->consumed;}
std::shared_ptr<Project> QuPathProjectPreview::import_new(const std::string& destination,bool losses,const std::atomic<bool>* cancelled) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);check_cancel(cancelled);
    if(impl_->consumed) throw std::invalid_argument("QuPath import preview already consumed");
    if(!losses && !impl_->issues.empty()) throw std::invalid_argument("QuPath import has reported losses; review before allow_losses=True");
    if(impl_->project->images().empty() && !impl_->images.empty()) throw std::invalid_argument("QuPath import has no available supported images");
    const auto output=detail::export_path(destination);
    const auto verify=[&]{impl_->verify(cancelled);impl_->protect_output(output,cancelled);};
    verify();
    impl_->project->save_new(output,512ull*1024*1024,1024ull*1024*1024,cancelled,verify);
    impl_->consumed=true;return impl_->project;
}
#if defined(QUPATHXX_HAS_PROJECT) && defined(QUPATHXX_HAS_INTERCHANGE)
namespace {
using Json=nlohmann::json;
Json parse(const std::string& bytes) {detail::StrictJson strict("QuPath project");Json::sax_parse(bytes,&strict);return Json::parse(bytes);}
std::string hash(const std::string& bytes) {Sha256 sha;sha.update(bytes.data(),bytes.size());return sha.finish();}
std::string absolute(const std::string& path) {detail::bounded_utf8(path,32768);if(path.empty()) throw std::invalid_argument("empty QuPath project path");return fs::absolute(fs::u8path(path)).lexically_normal().u8string();}
std::string text(const Json& value,std::size_t maximum=4096) {auto s=value.get<std::string>();detail::bounded_utf8(s,maximum);return s;}
std::string entry_id(const Json& value) {if(!value.is_number_unsigned() || !value.get<std::uint64_t>()) throw std::invalid_argument("QuPath entryID must be a positive integer");return std::to_string(value.get<std::uint64_t>());}
std::string uri_path(std::string uri,const fs::path& base) {
    if(uri.find_first_of("?#")!=std::string::npos) throw std::invalid_argument("unsupported image URI query/fragment");
    if(uri.rfind("file:",0)==0) {
        uri=uri.substr(5);
        if(uri.rfind("//localhost/",0)==0) uri=uri.substr(11);
        else if(uri.rfind("///",0)==0) uri=uri.substr(2);
    } else if(uri.find(':')!=std::string::npos) throw std::invalid_argument("only local file image URIs are supported");
    std::string decoded;
    auto digit=[](char c)->int {if(c>='0' && c<='9')return c-'0';if(c>='A'&&c<='F')return c-'A'+10;if(c>='a'&&c<='f')return c-'a'+10;return -1;};
    for(std::size_t i=0;i<uri.size();++i) {
        if(uri[i]=='%') {if(i+2>=uri.size() || digit(uri[i+1])<0 || digit(uri[i+2])<0) throw std::invalid_argument("invalid image URI escape");decoded+=char(digit(uri[i+1])*16+digit(uri[i+2]));i+=2;}
        else decoded+=uri[i];
    }
#ifdef _WIN32
    if(decoded.size()>3 && decoded[0]=='/' && decoded[2]==':') decoded.erase(0,1);
#endif
    detail::bounded_utf8(decoded,32768);auto path=fs::u8path(decoded);
    return absolute((path.is_absolute()?path:base/path).u8string());
}
std::optional<double> physical(const Json& value) {if(value.is_null()) return {};const auto n=value.get<double>();if(!std::isfinite(n) || n<=0) throw std::invalid_argument("invalid exchange calibration");return n;}
}
std::shared_ptr<const QuPathProjectPreview> preview_qupath_project_with_options(const std::string& path,
    const QuPathProjectImportOptions& options,const std::atomic<bool>* cancelled) {
    try {
    const auto& overrides=options.source_overrides;
    const auto& exchange=options.exchange_directory;
    auto state=std::make_shared<QuPathProjectPreview::Impl>();state->path=absolute(path);const auto base=fs::u8path(state->path).parent_path();
    const auto bytes=state->read(state->path,16*1024*1024,cancelled);const auto root=parse(bytes);
    if(root.at("version")!="0.7.0" || !root.at("images").is_array() || root.at("images").size()>1024) throw std::invalid_argument("unsupported QuPath project version or image count");
    std::set<std::string> ids;
    for(const auto& image:root.at("images")) if(!ids.insert(entry_id(image.at("entryID"))).second) throw std::invalid_argument("duplicate QuPath project entryID");
    for(const auto& [id,path]:overrides) if(!ids.count(id)) throw std::invalid_argument("source override has unknown entry ID");
    for(const auto& [id,reader]:options.reader_overrides) {
        if(!ids.count(id)) throw std::invalid_argument("reader override has unknown entry ID");
        if(!detail::valid_reader_plugin_id(reader.provider_id))
            throw std::invalid_argument("reader override requires an explicit native reader plugin ID");
        if(reader.options) {
            if(reader.options->empty()) throw std::invalid_argument("reader override options require a JSON object");
            detail::normalize_reader_plugin_options(*reader.options);
        }
    }
    auto index_path=(exchange.empty()?base/"qupathxx-exchange":fs::u8path(absolute(exchange)))/"index.json";
    std::map<std::string,Json> entries;Json bundle_files;bool exchange_v2=false;
    if(state->exists(index_path.u8string())) {
        const auto index=parse(state->read(index_path.u8string(),4*1024*1024,cancelled));
        exchange_v2=index.at("schema")=="qpx.qupath-project-exchange/2";
        if((!exchange_v2 && index.at("schema")!="qpx.qupath-project-exchange/1") || index.at("qupath_version")!="0.7.0" || index.at("project_sha256")!=hash(bytes)) throw std::invalid_argument("exchange does not match this QuPath project");
        if(exchange_v2)for(const auto& field:index.items())if(field.key()!="schema" && field.key()!="qupath_version" && field.key()!="project_sha256" && field.key()!="files" && field.key()!="images")throw std::invalid_argument("unsupported version2 exchange field");
        bundle_files=index.at("files");if(!bundle_files.is_object() || bundle_files.size()!=2 || !bundle_files.contains("classifiers/classes.json") || !bundle_files.contains("data/metadata.json")) throw std::invalid_argument("invalid exchange metadata bindings");
        if(!index.at("images").is_array() || index.at("images").size()>1024) throw std::invalid_argument("invalid exchange image list");
        for(const auto& item:index.at("images")) {
            const auto id=text(item.at("entry_id"));
            if(exchange_v2) try {
                if(!item.contains("representation") || !item.at("representation").is_string() || !item.contains("qpdata_sha256") || !item.at("qpdata_sha256").is_string())throw std::invalid_argument("invalid version2 exchange entry");
                const auto mode=text(item.at("representation")),digest=text(item.at("qpdata_sha256"));
                if(digest.size()!=64 || digest.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::invalid_argument("invalid version2 saved-data hash");
                if(mode!="native-saved-data" && mode!="geojson")throw std::invalid_argument("unsupported exchange representation");
                const std::set<std::string> native_fields{"entry_id","representation","qpdata_sha256"};
                const std::set<std::string> geo_fields{"entry_id","representation","qpdata_sha256","file","sha256","pixel_width_um","pixel_height_um","issues"};
                const auto& fields=mode=="native-saved-data"?native_fields:geo_fields;
                if(item.size()!=fields.size())throw std::invalid_argument("incomplete or ambiguous version2 exchange entry");
                for(const auto& field:item.items())if(!fields.count(field.key()))throw std::invalid_argument("unsupported version2 representation field");
                if(mode=="geojson") {
                    if(!item.at("file").is_string() || !item.at("sha256").is_string() || !item.at("issues").is_array())throw std::invalid_argument("invalid version2 GeoJSON fields");
                    const auto sha=text(item.at("sha256"));if(sha.size()!=64 || sha.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::invalid_argument("invalid version2 GeoJSON hash");
                    for(const auto& issue:item.at("issues"))if(!issue.is_string())throw std::invalid_argument("invalid version2 GeoJSON issue");
                    for(const auto key:{"pixel_width_um","pixel_height_um"})if(!item.at(key).is_null() && !item.at(key).is_number())throw std::invalid_argument("invalid version2 calibration field");
                }
            } catch(const std::invalid_argument& error) {
                throw std::invalid_argument("QuPath exchange entry "+id+": "+error.what());
            }
            if(!entries.emplace(id,item).second) throw std::invalid_argument("duplicate exchange entry ID: "+id);
        }
    }
    auto bound_read=[&](const std::string& relative,std::size_t limit)->std::optional<Json> {
        const auto name=(base/fs::u8path(relative)).u8string();const bool present=state->exists(name);
        if(!present) {if(!bundle_files.is_null() && !bundle_files.at(relative).is_null())throw std::invalid_argument("exchange project metadata is missing");return {};}
        const auto data=state->read(name,limit,cancelled);
        if(!bundle_files.is_null() && bundle_files.at(relative)!=hash(data))throw std::invalid_argument("exchange project metadata is stale");return parse(data);
    };
    std::vector<ObjectClass> classes;std::vector<std::string> defaults;
    if(const auto class_data=bound_read("classifiers/classes.json",1024*1024)) {
        const auto& list=class_data->at("pathClasses");if(!list.is_array() || list.size()>65536)throw std::invalid_argument("invalid project class list");
        std::map<std::string,ObjectClass> definitions;std::set<std::string> explicit_names;
        for(const auto& c:list) {
            for(const auto& item:c.items())if(item.key()!="name" && item.key()!="color")state->issue("class_properties_dropped","Unsupported class property: "+item.key());
            const auto path=detail::qupath_project_class_path(text(c.at("name")));
            const auto raw=c.contains("color")?detail::class_argb(c.at("color")):std::nullopt;
            std::string parent,key;
            for(std::size_t i=0;i<path.size();++i) {
                key=parent.empty()?path[i]:parent+": "+path[i];const bool leaf=i+1==path.size();
                const auto value=ObjectClass::definition(key,leaf?raw:std::nullopt,parent);
                const auto found=definitions.find(key);
                if(leaf && explicit_names.count(key) && !(found->second==value))throw std::invalid_argument("conflicting repeated project class definition");
                if(found==definitions.end() || (leaf && !explicit_names.count(key)))definitions.insert_or_assign(key,value);
                if(leaf)explicit_names.insert(key);parent=key;
            }
            defaults.push_back(key);
        }
        for(const auto& [name,c]:definitions)classes.push_back(c);
    }
    state->project->set_class_registry(classes,std::move(defaults));
    if(const auto metadata_value=bound_read("data/metadata.json",1024*1024)) {
        const auto& metadata=*metadata_value;if(!metadata.is_object() || metadata.size()>4096)throw std::invalid_argument("invalid project metadata");
        std::map<std::string,std::string> values;
        for(const auto& field:metadata.items())values.emplace(field.key(),text(field.value()));
        state->project->set_metadata(std::move(values));
    }
    for(auto it=root.begin();it!=root.end();++it) if(it.key()!="version" && it.key()!="createTimestamp" && it.key()!="modifyTimestamp" && it.key()!="uri" && it.key()!="lastID" && it.key()!="images") state->issue("project_fields_dropped","Unsupported project field: "+it.key());
    for(const auto& [id,item]:entries) if(!ids.count(id)) throw std::invalid_argument("exchange has unknown entry ID");
    for(const auto& image:root.at("images")) {
        check_cancel(cancelled);QuPathProjectImage info;info.source_id=entry_id(image.at("entryID"));info.name=text(image.at("imageName"));

        const auto data_path=(base/"data"/info.source_id/"data.qpdata").u8string();const bool has_data=state->exists(data_path);if(has_data) state->observe(data_path);
        if(entries.count(info.source_id) && !has_data) throw std::invalid_argument("exchange saved image data is missing");
        const auto& builder=image.at("serverBuilder");std::uint32_t series=0;
        bool source_present=false,openslide_builder=false;
        try {
            const auto provider=text(builder.at("providerClassName"));
            openslide_builder=provider=="qupath.ext.openslide.OpenSlideServerBuilder" ||
                              provider=="qupath.lib.images.servers.openslide.OpenSlideServerBuilder";
            for(auto it=builder.begin();it!=builder.end();++it) if(it.key()!="builderType" && it.key()!="providerClassName" && it.key()!="uri" && it.key()!="args" && it.key()!="metadata") throw std::invalid_argument("unsupported server builder field: "+it.key());
            if(builder.at("builderType")!="uri" || (!openslide_builder && provider!="qupath.lib.images.servers.bioformats.BioFormatsServerBuilder" && provider!="qupath.lib.images.servers.imageio.ImageIoImageServerBuilder")) throw std::invalid_argument("unsupported image server builder");
            const auto args=builder.value("args",Json::array());if(!args.is_array() || (!args.empty() && (args.size()!=2 || args[0]!="--series"))) throw std::invalid_argument("unsupported image server arguments");
            if(!args.empty()) {const auto value=text(args[1]);std::size_t consumed=0;const auto n=std::stoull(value,&consumed);if(consumed!=value.size() || value.empty() || value.find_first_not_of("0123456789")!=std::string::npos || n>65535) throw std::invalid_argument("invalid series");series=std::uint32_t(n);}
            if(auto replacement=overrides.find(info.source_id);replacement!=overrides.end()) {
                info.source_path=absolute(replacement->second);
                source_present=state->exists(info.source_path);
            }
            else {
                auto uri=builder.at("uri").get<std::string>();detail::bounded_utf8(uri,98304);info.source_path=uri_path(std::move(uri),base);
                source_present=state->exists(info.source_path);
                if(!source_present && root.contains("uri")) {
                    const auto previous=fs::u8path(uri_path(root.at("uri").get<std::string>(),base)).parent_path();
                    const auto relative=fs::u8path(info.source_path).lexically_relative(previous);
                    if(!relative.empty()) {
                        const auto relocated=absolute((base/relative).u8string());
                        if(relocated!=info.source_path && state->exists(relocated)) {
                            info.source_path=relocated;
                            source_present=true;
                        }
                    }
                }
            }
        } catch(const std::exception& e) {state->issue("unsupported_builder",info.name+": "+e.what());state->images.push_back(info);continue;}
        if(!source_present) {state->issue("missing_image",info.name+": source image is missing");state->images.push_back(info);continue;}
        std::shared_ptr<Document> doc;
        try {
            const auto override=options.reader_overrides.find(info.source_id);
            std::shared_ptr<ImageServer> plugin_server;
            if(override!=options.reader_overrides.end()) {
                if(series) throw std::invalid_argument("nonzero QuPath TIFF series cannot select a plugin view");
                const auto& reader=override->second;
                const auto selection=detail::select_reader(info.source_path,reader.provider_id,detail::ReaderPolicy::Project);
                info.reader=selection.provider_id;
                plugin_server=reader.options?detail::open_reader_with_plugin_options(info.source_path,selection,*reader.options,cancelled):
                    detail::open_reader(info.source_path,selection,{},cancelled);
                info.native_id=state->project->add_document(std::make_shared<Document>(plugin_server),info.name,
                                                           plugin_server->source_locator(),info.reader);
            } else {
                const auto selection=detail::select_reader(info.source_path,"auto",detail::ReaderPolicy::QuPathImport);
                info.reader=selection.provider_id;
                if(info.reader=="tiff" && openslide_builder && !series && has_openslide() &&
                   !is_ome_tiff_path(info.source_path))
                    info.reader="openslide";
                if(info.reader=="tiff") {
                    TiffOpenOptions opening;opening.view.series=series;
                    info.native_id=state->project->add_tiff_image(info.source_path,opening,info.name);
                } else {
                    if(series) throw std::invalid_argument("non-TIFF series selection unsupported");
                    info.native_id=state->project->add_image(info.source_path,info.reader,info.name);
                }
            }
            doc=state->project->document(info.native_id);const auto& metadata=doc->metadata();
            if(builder.contains("metadata")) {
                const auto& expected=builder["metadata"];const auto raw=doc->server()->raw_metadata(cancelled);
                if(expected.contains("sizeZ") && expected["sizeZ"]!=(raw?raw->z_planes:1)) throw std::invalid_argument("source Z count differs from project");
                if(expected.contains("sizeT") && expected["sizeT"]!=(raw?raw->timepoints:1)) throw std::invalid_argument("source time count differs from project");
                if(expected.contains("channels") && expected["channels"].size()!=(raw?raw->channels:3)) throw std::invalid_argument("source channel count differs from project");
                if(expected.contains("pixelType")) {auto declared=text(expected["pixelType"]);detail::ascii_lower_in_place(declared);if(declared!=(raw?sample_name(raw->sample_type):"uint8")) throw std::invalid_argument("source pixel type differs from project");}
            }
            if(builder.contains("metadata") && (builder["metadata"].at("width")!=metadata.width || builder["metadata"].at("height")!=metadata.height)) throw std::invalid_argument("image dimensions differ from the project");
            if(const auto source=doc->server()->reader_source()) {if(source->primary)state->observe(source->primary->path,source->primary.get());for(const auto& file:source->companions) state->observe(file.path,&file);}
            else state->observe(info.source_path);
            if(plugin_server) {
                const auto link=detail::capture_native_reader_plugin_link(*plugin_server);
                if(!link) throw std::runtime_error("Selected native reader did not capture a plugin link");
                state->reader_guards.emplace_back(plugin_server,cancelled);
                state->reader_bindings.emplace(info.source_id,link->implementation.sha256()+link->observed.directory_sha256);
            }
        } catch(const std::exception& e) {if(info.native_id)state->project->remove_image(info.native_id);info.native_id=0;state->issue("unavailable_image",info.name+": "+e.what());state->images.push_back(info);continue;}
        const auto entry=entries.find(info.source_id);
        const bool native_saved_data=has_data &&
            (entry==entries.end() || (exchange_v2 && entry->second.at("representation")=="native-saved-data"));
        doc->replace_class_registry(classes,"Import project classes");
        auto apply_calibration=[&](const Json& saved) {
            const Json empty=Json::object();
            const auto& metadata=builder.contains("metadata")?builder.at("metadata"):empty;
            const auto& entry_calibration=metadata.contains("pixelCalibration")?metadata.at("pixelCalibration"):empty;
            const auto& saved_calibration=saved.contains("pixelCalibration")?saved.at("pixelCalibration"):empty;
            if(!saved_calibration.is_object()) throw std::invalid_argument("invalid saved axis calibration");
            // Width and height are a pair. Z and the timestamp series fall back independently.
            const auto& calibration=(saved_calibration.contains("pixelWidth") || saved_calibration.contains("pixelHeight"))
                ?saved_calibration:entry_calibration;
            const bool has_x=calibration.contains("pixelWidth"),has_y=calibration.contains("pixelHeight");
            if(has_x || has_y) {
                auto axis=[&](const char* key)->std::optional<double> {
                    if(!calibration.contains(key)) return {};
                    const auto& quantity=calibration.at(key);
                    if(quantity.at("unit")==u8"\u00b5m") {
                        const auto& value=quantity.at("value");
                        return value=="NaN"?std::nullopt:physical(value);
                    }
                    if(quantity.at("unit")!="px")state->issue("calibration_unit",info.name+": unsupported calibration unit");
                    return {};
                };
                const auto x=axis("pixelWidth"),y=axis("pixelHeight");
                if(x && y)doc->set_calibration(*x,*y);
                else if(has_x && has_y && !x && !y)doc->clear_calibration();
                else state->issue("partial_calibration",info.name+": partial calibration cannot replace native reader calibration");
            }
            const auto& z_calibration=saved_calibration.contains("zSpacing")?saved_calibration:entry_calibration;
            const bool saved_has_times=saved_calibration.contains("timepoints");
            if(!saved_has_times && saved_calibration.contains("timeUnit"))
                detail::decode_qupath_axis_calibration(empty,saved_calibration);
            const auto& time_calibration=saved_has_times?saved_calibration:entry_calibration;
            const bool has_z=z_calibration.contains("zSpacing"),has_times=time_calibration.contains("timepoints");
            if(has_z || has_times) {
                auto axes=detail::decode_qupath_axis_calibration(z_calibration,time_calibration);
                if(!has_z)
                    axes=ImageAxisCalibration(doc->z_spacing_um(),axes.timepoints_seconds());
                else if(!has_times) {
                    const auto raw=doc->server()->raw_metadata(cancelled);
                    if(raw && raw->time_interval_seconds) {
                        if(raw->timepoints>ImageAxisCalibration::max_timepoints)
                            throw std::invalid_argument("source time domain exceeds calibration limit");
                        std::vector<double> times;
                        times.reserve(raw->timepoints);
                        for(std::uint32_t t=0;t<raw->timepoints;++t)
                            times.push_back(*raw->time_interval_seconds*t);
                        axes=ImageAxisCalibration(axes.z_spacing_um(),std::move(times));
                    }
                }
                doc->set_image_axis_calibration(std::move(axes));
            }
        };
        if(!native_saved_data) apply_calibration(Json::object());
        if(has_data) try {
            if(native_saved_data) {
                const auto contents=state->read(data_path,256ull*1024*1024,cancelled);
                if(entry!=entries.end() && entry->second.at("qpdata_sha256")!=hash(contents))throw std::invalid_argument("exchange image data is stale");
                const auto decoded=detail::decode_qupath_saved_data(contents,cancelled);
                const auto saved=parse(decoded.server_metadata);const auto& actual=doc->metadata();
                if(saved.at("width")!=actual.width || saved.at("height")!=actual.height)throw std::invalid_argument("saved image dimensions differ from source");
                const auto raw=doc->server()->raw_metadata(cancelled);
                if(saved.value("sizeZ",1)!=(raw?raw->z_planes:1) || saved.value("sizeT",1)!=(raw?raw->timepoints:1))throw std::invalid_argument("saved image axes differ from source");
                if(saved.contains("channels") && saved["channels"].size()!=(raw?raw->channels:3))throw std::invalid_argument("saved image channels differ from source");
                if(saved.contains("pixelType")) {auto type=text(saved["pixelType"]);detail::ascii_lower_in_place(type);if(type!=(raw?sample_name(raw->sample_type):"uint8"))throw std::invalid_argument("saved image sample type differs from source");}
                const auto imported=detail::import_annotations(*doc,detail::AnnotationTextImportRequest{"geojson",std::cref(decoded.geojson),detail::AnnotationQuPathClassContext{std::cref(state->project->classes())}});
                if(!decoded.tma_cores.empty()) {
                    std::vector<ObjectEdit> edits;edits.reserve(decoded.tma_cores.size());
                    for(std::size_t i=0;i<imported.source_ids.size();++i) {
                        const auto core=decoded.tma_cores.find(imported.source_ids[i]);
                        if(core!=decoded.tma_cores.end())edits.push_back(ObjectEdit::tma_metadata(imported.imported_ids[i],core->second));
                    }
                    if(edits.size()!=decoded.tma_cores.size())throw std::invalid_argument("saved TMA core identity mapping is incomplete");
                    doc->execute(edits,"Import saved TMA grid");
                }
                doc->set_image_properties(decoded.image_properties);
                doc->set_image_analysis_settings(decoded.image_settings);
                apply_calibration(saved);
                doc->set_image_data_properties(decoded.data_properties);
                info.source_object_ids=imported.source_ids;info.imported_object_ids=imported.imported_ids;
                for(auto issue:imported.issues) {issue.message=info.name+": "+issue.message;state->issues.push_back(std::move(issue));}
                for(auto issue:decoded.issues) {issue.message=info.name+": "+issue.message;state->issues.push_back(std::move(issue));}
            }
            else {
                FileFingerprintOptions options;options.byte_limit=512ull*1024*1024;
                const auto fingerprint=fingerprint_file(data_path,options,cancelled);
                FileVersion version{data_path,fingerprint->identity_scheme,fingerprint->identity,fingerprint->stamp_scheme,fingerprint->modified_token,fingerprint->change_token,fingerprint->bytes,fingerprint->finished_unix_ms};state->observe(data_path,&version);
                const auto& item=entry->second;if(item.at("qpdata_sha256")!=fingerprint->sha256) throw std::invalid_argument("exchange image data is stale");
                const auto filename=text(item.at("file"));if(filename.empty() || fs::u8path(filename).filename().u8string()!=filename || filename.find_first_of("\\/:")!=std::string::npos || filename=="." || filename=="..") throw std::invalid_argument("exchange filename must be a single component");
                const auto contents=state->read((index_path.parent_path()/fs::u8path(filename)).u8string(),256ull*1024*1024,cancelled);
                if(item.at("sha256")!=hash(contents)) throw std::invalid_argument("exchange annotation checksum mismatch");
                const auto imported=detail::import_annotations(*doc,detail::AnnotationTextImportRequest{"geojson",std::cref(contents),detail::AnnotationQuPathClassContext{std::cref(state->project->classes())}});
                info.source_object_ids=imported.source_ids;info.imported_object_ids=imported.imported_ids;
                for(auto issue:imported.issues) {issue.message=info.name+": "+issue.message;state->issues.push_back(std::move(issue));}
                auto x=physical(item.at("pixel_width_um")),y=physical(item.at("pixel_height_um"));
                if(x && y)doc->set_calibration(*x,*y);else if(!x && !y)doc->clear_calibration();else state->issue("partial_calibration",info.name+": partial calibration cannot replace native reader calibration");
                for(const auto& warning:item.at("issues")) state->issue("image_settings_dropped",info.name+": "+text(warning));
            }
        } catch(const Json::exception& error) {
            throw std::invalid_argument("QuPath image entry "+info.source_id+" ("+info.name+"): invalid QuPath project metadata: "+error.what());
        } catch(const std::invalid_argument& error) {
            throw std::invalid_argument("QuPath image entry "+info.source_id+" ("+info.name+"): "+error.what());
        }
        if(image.contains("metadata") && !image.at("metadata").is_null()) {
            const auto& values=image.at("metadata");if(!values.is_object() || values.size()>4096)throw std::invalid_argument("invalid project-entry metadata map");
            std::map<std::string,std::string> metadata;
            for(const auto& item:values.items())metadata.emplace(item.key(),text(item.value()));
            state->project->set_image_metadata(info.native_id,std::move(metadata));
        }
        std::optional<std::string> description;std::vector<std::string> tags;
        if(image.contains("description") && !image.at("description").is_null())description=text(image.at("description"),1024*1024);
        if(image.contains("tags") && !image.at("tags").is_null()) {
            const auto& values=image.at("tags");if(!values.is_array() || values.size()>4096)throw std::invalid_argument("invalid project-entry tags");
            tags.reserve(values.size());for(const auto& tag:values)tags.push_back(text(tag));
        }
        state->project->set_image_details(info.native_id,std::move(description),std::move(tags));
        doc->clear_history();info.objects=doc->object_count();info.available=true;state->images.push_back(std::move(info));
    }
    state->verify(cancelled);return std::shared_ptr<const QuPathProjectPreview>(new QuPathProjectPreview(std::move(state)));
    } catch(const Json::exception& e) {throw std::invalid_argument(std::string("invalid QuPath project metadata: ")+e.what());}
}
#else
std::shared_ptr<const QuPathProjectPreview> preview_qupath_project_with_options(const std::string&,const QuPathProjectImportOptions&,const std::atomic<bool>*) {throw std::runtime_error("QuPath project import requires project and interchange support");}
#endif
std::shared_ptr<const QuPathProjectPreview> preview_qupath_project(const std::string& path,
    const std::map<std::string,std::string>& overrides,const std::string& exchange,const std::atomic<bool>* cancelled) {
    return preview_qupath_project_with_options(path,{overrides,{},exchange},cancelled);
}
}
