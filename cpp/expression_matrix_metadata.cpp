#include "expression_matrix_internal.hpp"
#include "expression_matrix_external.hpp"
#include "h5ad_identity.hpp"
#include "qupathxx/format_plugin.h"
#ifdef QUPATHXX_HAS_PROJECT
#include <nlohmann/json.hpp>
namespace qpx::detail::matrix {
std::string frame_text(const CoordinateFrame& f){
    f.validate();nlohmann::json j={{"id",f.id},{"source_id",f.source_id},{"unit",f.unit==CoordinateUnit::Pixel?"pixel":"micrometre"},{"c",f.plane.c},{"z",f.plane.z},{"t",f.plane.t},{"width",f.width},{"height",f.height},{"image_level_zero",f.image_level_zero},{"micrometres_per_pixel",nullptr}};
    if(f.micrometres_per_pixel)j["micrometres_per_pixel"]=*f.micrometres_per_pixel;const auto s=j.dump();bounded_utf8(s,4096);return s;
}
namespace {
CoordinateFrame frame_value(const std::string& s){
    const auto j=nlohmann::json::parse(s);if(!j.is_object() || j.size()!=10)throw std::invalid_argument("Expression coordinate frame shape differs");
    CoordinateFrame f;f.id=j.at("id").get<std::string>();f.source_id=j.at("source_id").get<std::string>();const auto unit=j.at("unit").get<std::string>();if(unit!="pixel" && unit!="micrometre")throw std::invalid_argument("Expression coordinate unit unsupported");f.unit=unit=="pixel"?CoordinateUnit::Pixel:CoordinateUnit::Micrometre;
    const auto integer=[&](const char* key,std::int64_t minimum,std::int64_t maximum){const auto& v=j.at(key);if(!v.is_number_integer() || (v.is_number_unsigned() && v.get<std::uint64_t>()>std::uint64_t(maximum)))throw std::invalid_argument("Expression frame integer type/range differs");const auto n=v.get<std::int64_t>();if(n<minimum || n>maximum)throw std::invalid_argument("Expression frame integer out of range");return n;};
    f.plane=ObjectPlane(std::int32_t(integer("c",-1,65535)),std::uint32_t(integer("z",0,65535)),std::uint32_t(integer("t",0,65535)));
    f.width=integer("width",0,9007199254740992LL);f.height=integer("height",0,9007199254740992LL);f.image_level_zero=j.at("image_level_zero").get<bool>();const auto& pitch=j.at("micrometres_per_pixel");if(!pitch.is_null()){if(!pitch.is_array() || pitch.size()!=2)throw std::invalid_argument("Expression calibration requires two axes");f.micrometres_per_pixel=pitch.get<std::array<double,2>>();}f.validate();return f;
}
void typed_domain(ExpressionValueDomain domain,const std::string& label){
    bounded_utf8(label,128);
    if((domain!=ExpressionValueDomain::Counts && domain!=ExpressionValueDomain::Continuous) || label.empty() ||
        label.find_first_of(std::string("\0\t\r\n",4))!=std::string::npos ||
        (domain==ExpressionValueDomain::Counts?label!="raw-counts":label=="raw-counts"))
        throw std::invalid_argument("Typed external expression domain/label differs");
}
}
bool typed_external(const ExpressionMatrixMetadata& m) noexcept{
    return m.input_profile==typed_external_profile || m.input_profile==sparse_file_external_profile;
}
namespace {
bool typed_file_receipt(const ExpressionMatrixMetadata& m,const ExternalMatrixReceipt& receipt) {
    const auto abi=receipt.reader.provider.abi;
    return m.input_profile==sparse_file_external_profile ? abi==QPX_MATRIX_ABI_V5 :
        abi==QPX_MATRIX_ABI_V2 || abi==QPX_MATRIX_ABI_V5;
}
}
std::string typed_external_source_hash(const ExpressionMatrixMetadata& m){
    if(!typed_external(m))throw std::invalid_argument("Typed external expression profile differs");
    if(m.input_profile==sparse_file_external_profile &&
       (!m.observations || !m.features || m.features>UINT64_MAX/m.observations || m.entries>m.features*m.observations))
        throw std::invalid_argument("Sparse file matrix entry count exceeds its axes");
    typed_domain(m.domain,m.value_domain);
    Sha256 h;text(h,"qpx.expression-matrix/5");text(h,m.input_profile);text(h,m.value_domain);
    h.integer(m.features);h.integer(m.observations);h.integer(m.entries);for(const auto& s:m.input_sha256)text(h,s);
    h.integer(std::uint64_t(m.domain));text(h,m.spatial_frame?m.spatial_frame->sha256():"");text(h,m.spatial_sha256);return h.finish();
}
std::string typed_external_recipe_identity(const ExternalMatrixReceipt& receipt,const CoordinateFrame& frame,
        ExpressionValueDomain domain,const std::string& value_domain){
    typed_domain(domain,value_domain);
    const auto abi=receipt.reader.provider.abi;
    if((abi!=QPX_MATRIX_ABI_V2 && abi!=QPX_MATRIX_ABI_V5) || receipt.reader.provider.domain!=FormatPluginDomain::Matrix)
        throw std::invalid_argument("Typed external expression recipe requires a typed single-file matrix ABI");
    Sha256 hash;text(hash,"qpx.external-matrix-recipe/2");text(hash,format_plugin_receipt_identity(receipt.reader));
    text(hash,external_positions_json(receipt));text(hash,frame.sha256());hash.integer(std::uint64_t(domain));text(hash,value_domain);return hash.finish();
}
bool store_external(const ExpressionMatrixMetadata& m) noexcept{
    return m.input_profile==store_external_profile || m.input_profile==sparse_store_external_profile;
}
static std::string store_source_json(const ExternalMatrixStoreReceipt& receipt){
    const auto& key=receipt.primary_key;bounded_utf8(key,4096);
    if(key.empty() || key.front()=='/' || key.find_first_of("\\:")!=std::string::npos)
        throw std::invalid_argument("Invalid stored matrix primary key");
    std::size_t begin=0;
    while(begin<=key.size()){
        const auto end=key.find('/',begin),length=(end==std::string::npos?key.size():end)-begin;
        if(!length || (length==1 && key[begin]=='.') || (length==2 && key[begin]=='.' && key[begin+1]=='.'))
            throw std::invalid_argument("Invalid stored matrix primary key component");
        if(end==std::string::npos)break;begin=end+1;
    }
    digest(receipt.observed_sha256);digest(receipt.content_sha256);
    if(receipt.matrix.reader.provider.domain!=FormatPluginDomain::Matrix ||
       (receipt.matrix.reader.provider.abi!=3 && receipt.matrix.reader.provider.abi!=4) ||
       receipt.matrix.reader.source_sha256!=receipt.content_sha256 || !receipt.files || receipt.files>1000000 ||
       !receipt.bytes || receipt.bytes>UINT64_C(16)*1024*1024*1024)
        throw std::invalid_argument("Invalid directory matrix source receipt");
    const auto value=nlohmann::json{{"schema","qpx.external-matrix-store/1"},{"source_scope","directory_store"},
        {"primary_key",key},{"observed_sha256",receipt.observed_sha256},{"content_sha256",receipt.content_sha256},
        {"files",receipt.files},{"bytes",receipt.bytes}}.dump();
    bounded_utf8(value,32768);return value;
}
std::string external_store_json(const ExternalMatrixStoreReceipt& receipt){
    (void)external_positions_json(receipt.matrix);
    return store_source_json(receipt);
}
static ExternalMatrixStoreReceipt store_source_value(ExternalMatrixStoreReceipt receipt,const std::string& store){
    if(store.size()>32768)throw std::length_error("Directory matrix receipt exceeds bounds");
    const auto value=nlohmann::json::parse(store);
    if(!value.is_object() || value.size()!=7 || value.at("schema")!="qpx.external-matrix-store/1" || value.at("source_scope")!="directory_store")
        throw std::invalid_argument("Directory matrix receipt shape/scope differs");
    receipt.primary_key=value.at("primary_key").get<std::string>();receipt.observed_sha256=value.at("observed_sha256").get<std::string>();receipt.content_sha256=value.at("content_sha256").get<std::string>();
    const auto integer=[&](const char* key){const auto& v=value.at(key);if(!v.is_number_integer() || (!v.is_number_unsigned() && v.get<std::int64_t>()<0))throw std::invalid_argument("Directory receipt size is not unsigned integer");return v.get<std::uint64_t>();};
    receipt.files=integer("files");receipt.bytes=integer("bytes");
    if(store_source_json(receipt)!=store)throw std::invalid_argument("Directory matrix receipt is not canonical");return receipt;
}
ExternalMatrixStoreReceipt external_store_receipt_value(const std::string& reader,
        const std::string& positions,const std::string& store){
    ExternalMatrixStoreReceipt receipt;receipt.matrix=external_receipt_value(reader,positions);
    return store_source_value(std::move(receipt),store);
}

std::string linked_store_recipe(const LinkedStoreReceipt& receipt,ExpressionValueDomain domain,const std::string& label){
    typed_domain(domain,label);digest(receipt.target_frame_sha256);
    if(receipt.source.matrix.reader.provider.abi!=QPX_MATRIX_ABI_V4 || receipt.source.primary_key!="zarr.json")
        throw std::invalid_argument("Linked expression requires a Zarr 3 directory matrix receipt");
    Sha256 hash;text(hash,"qpx.linked-matrix-store-recipe/1");
    text(hash,format_plugin_receipt_identity(receipt.source.matrix.reader));text(hash,store_source_json(receipt.source));
    text(hash,receipt.target_frame_sha256);hash.integer(std::uint64_t(domain));text(hash,label);
    return hash.finish();
}
std::string linked_store_source_hash(const ExpressionMatrixMetadata& m){
    if(m.input_profile!=linked_store_external_profile || m.spatial_frame || !m.spatial_sha256.empty() ||
       m.entries>m.features*m.observations)throw std::invalid_argument("Invalid linked expression dimensions/profile");
    Sha256 hash;text(hash,"qpx.expression-matrix/9");text(hash,m.input_profile);text(hash,m.value_domain);
    hash.integer(m.features);hash.integer(m.observations);hash.integer(m.entries);
    for(const auto& h:m.input_sha256)text(hash,h);
    hash.integer(std::uint64_t(m.domain));return hash.finish();
}
void begin_polygon_expression_links(Sha256& hash,std::uint64_t count){
    text(hash,"qpx.polygon-expression-links/1");hash.integer(count);
}
void hash_polygon_expression_link(Sha256& hash,std::uint64_t index,const PolygonExpressionLink& row){
    if(!row.object_id)throw std::invalid_argument("Polygon expression link needs a saved object ID");
    spatial_identifier(row.observation_id);spatial_identifier(row.region);spatial_identifier(row.instance);
    digest(row.shape_sha256);digest(row.descriptor_sha256);digest(row.object_source_sha256);
    hash.integer(index);hash.integer(row.object_id);
    for(const auto* key:{&row.observation_id,&row.region,&row.instance,&row.shape_sha256,&row.descriptor_sha256,&row.object_source_sha256})text(hash,*key);
}
PolygonExpressionLink polygon_expression_link(Statement& row){
    return {row.value(1),row.text(2,256),row.text(3,256),row.text(4,256),row.text(5,64),row.text(6,64),row.text(7,64)};
}
static LinkedStoreReceipt linked_receipt_value(const std::string& reader,const std::string& store,const std::string& frame){
    ExternalMatrixStoreReceipt receipt;receipt.matrix.reader=parse_format_plugin_receipt(reader);
    if(format_plugin_receipt_json(receipt.matrix.reader)!=reader)throw std::invalid_argument("Linked matrix reader receipt is not canonical");
    return {store_source_value(std::move(receipt),store),frame};
}
LinkedStoreReceipt load_linked_store_receipt(Database& db){
    Statement rows(db,"SELECT key,value FROM metadata WHERE key IN ('external_reader','external_store','target_frame_sha256')");
    std::map<std::string,std::string> values;
    while(rows.step())values.emplace(rows.text(0,64),rows.text(1,32768));
    return linked_receipt_value(values.at("external_reader"),values.at("external_store"),values.at("target_frame_sha256"));
}
void write_linked_store_metadata(Database& db,const ExpressionMatrixMetadata& m,const LinkedStoreReceipt& receipt){
    if(receipt.source.content_sha256!=m.input_sha256[0] || linked_store_recipe(receipt,m.domain,m.value_domain)!=m.input_sha256[1] ||
       linked_store_source_hash(m)!=m.source_sha256)throw std::invalid_argument("Invalid linked matrix metadata");
    const std::map<std::string,std::string> values{{"schema","qpx.expression-matrix/9"},{"domain",m.value_domain},
        {"format",m.input_profile},{"features",std::to_string(m.features)},{"observations",std::to_string(m.observations)},
        {"entries",std::to_string(m.entries)},{"matrix_sha256",m.input_sha256[0]},{"features_sha256",m.input_sha256[1]},
        {"observations_sha256",m.input_sha256[2]},{"source_sha256",m.source_sha256},{"complete","1"},
        {"value_kind",m.domain==ExpressionValueDomain::Counts?"counts":"continuous"},
        {"external_reader",format_plugin_receipt_json(receipt.source.matrix.reader)},{"external_store",store_source_json(receipt.source)},
        {"target_frame_sha256",receipt.target_frame_sha256}};
    Statement insert(db,"INSERT INTO metadata VALUES(?,?)");
    for(const auto& [key,value]:values){insert.text(1,key);insert.text(2,value);insert.step();insert.reset();}
}
std::string store_external_recipe_identity(const ExternalMatrixStoreReceipt& receipt,const CoordinateFrame& frame,
        ExpressionValueDomain domain,const std::string& value_domain){
    typed_domain(domain,value_domain);
    Sha256 hash;text(hash,"qpx.external-matrix-store-recipe/1");text(hash,format_plugin_receipt_identity(receipt.matrix.reader));
    text(hash,external_positions_json(receipt.matrix));text(hash,external_store_json(receipt));text(hash,frame.sha256());
    hash.integer(std::uint64_t(domain));text(hash,value_domain);return hash.finish();
}
std::string store_external_source_hash(const ExpressionMatrixMetadata& m){
    if(!store_external(m))throw std::invalid_argument("Directory matrix input profile differs");typed_domain(m.domain,m.value_domain);
    if(!m.features || !m.observations || m.features>UINT64_MAX/m.observations ||
       (m.input_profile==sparse_store_external_profile ? m.entries>m.features*m.observations :
                                                       m.entries!=m.features*m.observations))
        throw std::invalid_argument("Directory matrix entry count differs from its profile and axes");
    Sha256 h;text(h,"qpx.expression-matrix/6");text(h,m.input_profile);text(h,m.value_domain);
    h.integer(m.features);h.integer(m.observations);h.integer(m.entries);for(const auto& s:m.input_sha256)text(h,s);
    h.integer(std::uint64_t(m.domain));text(h,m.spatial_frame?m.spatial_frame->sha256():"");text(h,m.spatial_sha256);return h.finish();
}
void store_meta(Database& db,const ExpressionMatrixMetadata& m){
    if(external(m) || typed_external(m) || store_external(m))throw std::invalid_argument("External expression metadata requires its typed receipt");
    const bool old=legacy(m), market=market_real(m);std::map<std::string,std::string> values{{"schema",old?"qpx.expression-matrix/1":market?"qpx.expression-matrix/7":"qpx.expression-matrix/3"},{"domain",m.value_domain},{"format",m.input_profile},{"features",std::to_string(m.features)},{"observations",std::to_string(m.observations)},{"entries",std::to_string(m.entries)},{"matrix_sha256",m.input_sha256[0]},{"features_sha256",m.input_sha256[1]},{"observations_sha256",m.input_sha256[2]},{"source_sha256",m.source_sha256},{"complete","1"}};
    if(!old && !market){if(!m.spatial_frame)throw std::invalid_argument("Schema2 matrix needs explicit coordinates/frame");values.emplace("value_kind",m.domain==ExpressionValueDomain::Counts?"counts":"continuous");values.emplace("coordinate_frame",frame_text(*m.spatial_frame));values.emplace("coordinate_sha256",m.spatial_sha256);values.emplace("input_matrix",m.input_matrix);values.emplace("input_spatial",m.input_spatial);}
    Statement insert(db,"INSERT INTO metadata VALUES(?,?)");for(const auto& [key,value]:values){insert.text(1,key);insert.text(2,value);insert.step();insert.reset();}
}
ExpressionMatrixMetadata load_meta(Database& db,bool* named_observations,const std::atomic<bool>* cancelled){
    Statement application(db,"PRAGMA application_id");if(!application.step() || application.number(0)!=0x51505845)throw std::invalid_argument("Not a qupathxx expression sidecar");
    Statement schema(db,"PRAGMA user_version");if(!schema.step())throw std::invalid_argument("Expression sidecar version absent");const auto version=schema.number(0);if(version<1 || version>9)throw std::invalid_argument("Unsupported expression sidecar version");
    const bool linked=version==9;
    const bool named=version==8,typed_file=version==5 || named;
    Statement tables(db,"SELECT name,type,wr,strict FROM pragma_table_list WHERE schema='main' AND name IN ('metadata','features','observations','counts','coordinates')");std::size_t count=0;
    while(tables.step()){const auto name=tables.text(0,32);if(tables.text(1,16)!="table" || tables.number(3)!=1 || tables.number(2)!=(name=="counts" || name=="metadata"?1u:0u))throw std::invalid_argument("Expression sidecar table layout differs");++count;}if(count!=((version==1 || version==7 || linked)?4u:5u))throw std::invalid_argument("Expression sidecar tables missing");
    {Statement columns(db,"PRAGMA table_info(counts)");unsigned col=0;const char* names[]={"feature","observation","value"};while(columns.step()){if(col>=3 || columns.text(1,32)!=names[col] || columns.text(2,16)!=(col==2?"BLOB":"INTEGER") || columns.number(3)!=1 || columns.number(5)!=(col==2?0u:col+1))throw std::invalid_argument("Expression sparse index layout differs");++col;}if(col!=3)throw std::invalid_argument("Expression sparse index incomplete");}
    if(version>=2 && version!=7 && !linked){Statement columns(db,"PRAGMA table_info(coordinates)");unsigned col=0;const char* names[]={"observation","x","y","sha256"};while(columns.step()){if(col>=4 || columns.text(1,32)!=names[col] || columns.text(2,16)!=(col==0?"INTEGER":col==3?"TEXT":"BLOB") || columns.number(3)!=1 || columns.number(5)!=(col==0?1u:0u))throw std::invalid_argument("Expression coordinate index layout differs");++col;}if(col!=4)throw std::invalid_argument("Expression coordinate index incomplete");}
    Statement rows(db,"SELECT key,value FROM metadata");std::map<std::string,std::string> values;const std::size_t fields=(version==1 || version==7)?11:version==2?14:version==6?17:linked?15:16;while(rows.step()){const auto key=rows.text(0,64);if(values.size()==fields || !values.emplace(key,rows.text(1,version>=4 && (key=="external_reader" || key=="external_store")?32768:4096)).second)throw std::invalid_argument("Expression metadata shape differs");}
    if(values.size()!=fields || values.at("schema")!="qpx.expression-matrix/"+std::to_string(version) || values.at("complete")!="1")throw std::invalid_argument("Incomplete/unsupported expression sidecar");
    ExpressionMatrixMetadata m;m.features=spatial_unsigned(values.at("features"));m.observations=spatial_unsigned(values.at("observations"));m.entries=spatial_unsigned(values.at("entries"));
    if(!m.features || m.features>1000000 || !m.observations || m.observations>1000000 || m.entries>1000000000)throw std::invalid_argument("Expression metadata dimensions exceed contract");m.input_profile=values.at("format");m.value_domain=values.at("domain");
    if(linked){
        const auto& kind=values.at("value_kind");if(kind!="counts" && kind!="continuous")throw std::invalid_argument("Unsupported linked expression value kind");
        m.domain=kind=="counts"?ExpressionValueDomain::Counts:ExpressionValueDomain::Continuous;
        m.input_sha256={values.at("matrix_sha256"),values.at("features_sha256"),values.at("observations_sha256")};
        for(const auto& h:m.input_sha256)digest(h);
        m.source_sha256=values.at("source_sha256");
        const auto receipt=linked_receipt_value(values.at("external_reader"),values.at("external_store"),values.at("target_frame_sha256"));
        if(receipt.source.content_sha256!=m.input_sha256[0] || linked_store_recipe(receipt,m.domain,m.value_domain)!=m.input_sha256[1] ||
           linked_store_source_hash(m)!=m.source_sha256)throw std::invalid_argument("Linked matrix metadata identity differs");
        Statement layout(db,"SELECT type,wr,strict,ncol FROM pragma_table_list WHERE schema='main' AND name='polygon_links'");
        if(!layout.step() || layout.text(0,16)!="table" || layout.number(1)!=0 || layout.number(2)!=1 || layout.number(3)!=7)
            throw std::invalid_argument("Polygon link table layout differs");
        Statement axis(db,"SELECT count(*) FROM observations");
        if(!axis.step() || axis.number(0)!=m.observations)throw std::invalid_argument("Linked matrix observation axis differs");
        Statement links(db,"SELECT l.observation,l.object_id,o.id,l.region,l.instance,l.shape_sha256,l.descriptor_sha256,l.object_source_sha256 FROM polygon_links l LEFT JOIN observations o ON o.idx=l.observation ORDER BY l.observation");
        Sha256 hash;begin_polygon_expression_links(hash,m.observations);std::uint64_t index=0;
        while(links.step()){
            if((index&4095)==0){workflow_checkpoint(cancelled);db.admit(0);}
            if(index>=m.observations || links.number(0)!=index)throw std::invalid_argument("Polygon links differ from the observation axis");
            hash_polygon_expression_link(hash,index++,polygon_expression_link(links));
        }
        if(index!=m.observations || hash.finish()!=m.input_sha256[2])throw std::invalid_argument("Polygon link axis identity differs");
        if(named_observations)*named_observations=false;
        return m;
    }
    if(version==1){if(!legacy(m) || m.value_domain!="raw-counts")throw std::invalid_argument("Unsupported legacy expression format/domain");}
    else if(version==7){
        if(!market_real(m))throw std::invalid_argument("Unsupported Matrix Market real profile");
        validate_market_domain(m.value_domain);m.domain=ExpressionValueDomain::Continuous;
    }
    else {
        if(version==4){if(m.input_profile!=external_profile)throw std::invalid_argument("Unsupported external expression input profile");}
        else if(typed_file){if(!typed_external(m))throw std::invalid_argument("Unsupported typed external expression input profile");}
        else if(version==6){if(!store_external(m))throw std::invalid_argument("Unsupported directory expression input profile");}
        else if(m.input_profile!="h5ad-array/1" && m.input_profile!="h5ad-csr_matrix/1" && m.input_profile!="h5ad-csc_matrix/1" &&
                (version!=3 || m.input_profile!=h5ad_native_profile))throw std::invalid_argument("Unsupported H5AD expression input profile");
        const auto& kind=values.at("value_kind");if(kind!="counts" && kind!="continuous")throw std::invalid_argument("Unsupported expression value kind");m.domain=kind=="counts"?ExpressionValueDomain::Counts:ExpressionValueDomain::Continuous;bounded_utf8(m.value_domain,128);
        if(m.value_domain.empty() || (m.domain==ExpressionValueDomain::Counts?m.value_domain!="raw-counts":m.value_domain=="raw-counts"))throw std::invalid_argument("Expression domain label differs from stored kind");
        m.spatial_frame=frame_value(values.at("coordinate_frame"));m.spatial_sha256=values.at("coordinate_sha256");digest(m.spatial_sha256);if(version==3){m.input_matrix=values.at("input_matrix");m.input_spatial=values.at("input_spatial");}
    }
    m.input_sha256={values.at("matrix_sha256"),values.at("features_sha256"),values.at("observations_sha256")};for(const auto& s:m.input_sha256)digest(s);
    if(version==3){
        H5adOptions p;p.matrix=m.input_matrix;p.spatial=m.input_spatial;p.domain=m.domain;p.value_domain=m.value_domain;p.frame=*m.spatial_frame;p.validate();
        auto recipe=h5ad_input_identity(m.input_sha256[0],p);
        if(m.input_profile==h5ad_native_profile) {
            if(p.matrix!="X" || p.spatial!="obsm/spatial")throw std::invalid_argument("Stored native H5AD dataset keys differ");
            recipe=h5ad_native_input_identity(recipe);
        }
        if(recipe!=m.input_sha256[1])throw std::invalid_argument("Stored H5AD selection/frame/domain recipe identity differs");
    }
    if(version==4){const auto receipt=external_receipt_value(values.at("external_reader"),values.at("external_positions"));if(m.domain!=ExpressionValueDomain::Counts || m.value_domain!="raw-counts" || receipt.reader.provider.abi!=1 || receipt.reader.source_sha256!=m.input_sha256[0] || external_recipe_identity(receipt,*m.spatial_frame)!=m.input_sha256[1])throw std::invalid_argument("External expression recipe/source identity differs");}
    if(typed_file){const auto receipt=external_receipt_value(values.at("external_reader"),values.at("external_positions"));if(!typed_file_receipt(m,receipt) || receipt.reader.source_sha256!=m.input_sha256[0] || typed_external_recipe_identity(receipt,*m.spatial_frame,m.domain,m.value_domain)!=m.input_sha256[1])throw std::invalid_argument("Typed external expression recipe/source identity differs");}
    if(version==6){const auto receipt=external_store_receipt_value(values.at("external_reader"),values.at("external_positions"),values.at("external_store"));if((m.input_profile==sparse_store_external_profile && receipt.matrix.reader.provider.abi!=4) || receipt.content_sha256!=m.input_sha256[0] || store_external_recipe_identity(receipt,*m.spatial_frame,m.domain,m.value_domain)!=m.input_sha256[1])throw std::invalid_argument("Directory expression recipe/source identity differs");}
    m.source_sha256=values.at("source_sha256");digest(m.source_sha256);if((version==6?store_external_source_hash(m):typed_file?typed_external_source_hash(m):source_hash(m))!=m.source_sha256)throw std::invalid_argument("Expression metadata identity differs");
    if(named) {
        Statement observations(db,"SELECT idx,id,name FROM observations ORDER BY idx");
        Sha256 hash;
        begin_named_observation_axis(hash,m.observations);
        std::uint64_t index=0;
        bool has_name=false;
        while(observations.step()) {
            if((index&4095)==0){workflow_checkpoint(cancelled);db.admit(0);}
            if(index>=m.observations || observations.number(0)!=index++)
                throw std::invalid_argument("Named observation axis differs from matrix dimensions");
            text(hash,spatial_identifier(observations.text(1)));
            const auto name=observations.text(2);
            text(hash,name);
            has_name|=!name.empty();
        }
        if(index!=m.observations || !has_name || hash.finish()!=m.input_sha256[2])
            throw std::invalid_argument("Named observation axis identity differs");
    }
    if(named_observations)*named_observations=named;
    return m;
}
std::string external_positions_json(const ExternalMatrixReceipt& receipt){
    digest(receipt.positions_sha256);SpatialPositionOptions positions;positions.columns=receipt.position_columns;positions.validate();
    if(receipt.reader.provider.domain!=FormatPluginDomain::Matrix)throw std::invalid_argument("External matrix receipt has another provider domain");
    (void)format_plugin_receipt_identity(receipt.reader);
    return nlohmann::json{{"schema","qpx.external-matrix-positions/1"},{"positions_sha256",receipt.positions_sha256},{"columns",receipt.position_columns},{"feature_name","source-name-or-id"},{"feature_type","feature"}}.dump();
}
ExternalMatrixReceipt external_receipt_value(const std::string& reader,const std::string& positions){
    if(reader.size()>32768 || positions.size()>4096)throw std::length_error("External matrix receipt exceeds bounds");
    ExternalMatrixReceipt receipt;receipt.reader=parse_format_plugin_receipt(reader);
    const auto value=nlohmann::json::parse(positions);
    if(!value.is_object() || value.size()!=5 || value.at("schema")!="qpx.external-matrix-positions/1" || value.at("feature_name")!="source-name-or-id" || value.at("feature_type")!="feature")throw std::invalid_argument("External position recipe shape differs");
    receipt.positions_sha256=value.at("positions_sha256").get<std::string>();receipt.position_columns=value.at("columns").get<std::array<std::string,3>>();
    if(external_positions_json(receipt)!=positions || format_plugin_receipt_json(receipt.reader)!=reader)throw std::invalid_argument("External matrix receipt is not canonical");return receipt;
}
std::string external_recipe_identity(const ExternalMatrixReceipt& receipt,const CoordinateFrame& frame){
    Sha256 hash;text(hash,"qpx.external-matrix-recipe/1");text(hash,format_plugin_receipt_identity(receipt.reader));text(hash,external_positions_json(receipt));text(hash,frame.sha256());return hash.finish();
}
void store_external_meta(Database& db,const ExpressionMatrixMetadata& m,const ExternalMatrixReceipt& receipt,bool named_observations){
    if(typed_external(m)) {
        if(!typed_file_receipt(m,receipt) || !m.spatial_frame || !m.input_matrix.empty() || !m.input_spatial.empty() || receipt.reader.source_sha256!=m.input_sha256[0] ||
            typed_external_recipe_identity(receipt,*m.spatial_frame,m.domain,m.value_domain)!=m.input_sha256[1] ||
            typed_external_source_hash(m)!=m.source_sha256)throw std::invalid_argument("Invalid typed external matrix metadata");
        std::map<std::string,std::string> values{{"schema",named_observations?"qpx.expression-matrix/8":"qpx.expression-matrix/5"},{"domain",m.value_domain},{"format",m.input_profile},{"features",std::to_string(m.features)},{"observations",std::to_string(m.observations)},{"entries",std::to_string(m.entries)},{"matrix_sha256",m.input_sha256[0]},{"features_sha256",m.input_sha256[1]},{"observations_sha256",m.input_sha256[2]},{"source_sha256",m.source_sha256},{"complete","1"},{"value_kind",m.domain==ExpressionValueDomain::Counts?"counts":"continuous"},{"coordinate_frame",frame_text(*m.spatial_frame)},{"coordinate_sha256",m.spatial_sha256},{"external_reader",format_plugin_receipt_json(receipt.reader)},{"external_positions",external_positions_json(receipt)}};
        Statement insert(db,"INSERT INTO metadata VALUES(?,?)");for(const auto& [key,value]:values){insert.text(1,key);insert.text(2,value);insert.step();insert.reset();}
        return;
    }
    if(!external(m) || m.domain!=ExpressionValueDomain::Counts || m.value_domain!="raw-counts" || receipt.reader.provider.abi!=1 || !m.spatial_frame || !m.input_matrix.empty() || !m.input_spatial.empty() || receipt.reader.source_sha256!=m.input_sha256[0] || external_recipe_identity(receipt,*m.spatial_frame)!=m.input_sha256[1])throw std::invalid_argument("Invalid typed external matrix metadata");
    std::map<std::string,std::string> values{{"schema","qpx.expression-matrix/4"},{"domain",m.value_domain},{"format",m.input_profile},{"features",std::to_string(m.features)},{"observations",std::to_string(m.observations)},{"entries",std::to_string(m.entries)},{"matrix_sha256",m.input_sha256[0]},{"features_sha256",m.input_sha256[1]},{"observations_sha256",m.input_sha256[2]},{"source_sha256",m.source_sha256},{"complete","1"},{"value_kind","counts"},{"coordinate_frame",frame_text(*m.spatial_frame)},{"coordinate_sha256",m.spatial_sha256},{"external_reader",format_plugin_receipt_json(receipt.reader)},{"external_positions",external_positions_json(receipt)}};
    Statement insert(db,"INSERT INTO metadata VALUES(?,?)");for(const auto& [key,value]:values){insert.text(1,key);insert.text(2,value);insert.step();insert.reset();}
}
std::optional<ExternalMatrixReceipt> load_external_receipt(Database& db){
    Statement schema(db,"PRAGMA user_version");if(!schema.step())throw std::invalid_argument("Expression sidecar version absent");const auto version=schema.number(0);if(version==6){const auto receipt=load_external_store_receipt(db);if(!receipt)throw std::invalid_argument("Directory matrix receipt is missing");return receipt->matrix;}if(version!=4 && version!=5 && version!=8)return {};
    Statement rows(db,"SELECT key,value FROM metadata WHERE key IN ('external_reader','external_positions')");std::map<std::string,std::string> values;
    while(rows.step()){const auto key=rows.text(0,64);if(!values.emplace(key,rows.text(1,key=="external_reader"?32768:4096)).second)throw std::invalid_argument("Duplicate external matrix receipt");}
    if(values.size()!=2)throw std::invalid_argument("External matrix receipt is incomplete");auto result=external_receipt_value(values.at("external_reader"),values.at("external_positions"));
    const auto abi=result.reader.provider.abi;
    if(version==4?abi!=1:(abi!=QPX_MATRIX_ABI_V2 && abi!=QPX_MATRIX_ABI_V5))
        throw std::invalid_argument("External matrix receipt ABI differs from stored profile");
    return result;
}
void write_external_store_metadata(Database& db,const ExpressionMatrixMetadata& m,const ExternalMatrixStoreReceipt& receipt){
    if(!store_external(m) || !m.spatial_frame || !m.input_matrix.empty() || !m.input_spatial.empty() ||
       (m.input_profile==sparse_store_external_profile && receipt.matrix.reader.provider.abi!=4) ||
       receipt.content_sha256!=m.input_sha256[0] || store_external_recipe_identity(receipt,*m.spatial_frame,m.domain,m.value_domain)!=m.input_sha256[1] ||
       store_external_source_hash(m)!=m.source_sha256)throw std::invalid_argument("Invalid directory matrix metadata");
    std::map<std::string,std::string> values{{"schema","qpx.expression-matrix/6"},{"domain",m.value_domain},{"format",m.input_profile},{"features",std::to_string(m.features)},{"observations",std::to_string(m.observations)},{"entries",std::to_string(m.entries)},{"matrix_sha256",m.input_sha256[0]},{"features_sha256",m.input_sha256[1]},{"observations_sha256",m.input_sha256[2]},{"source_sha256",m.source_sha256},{"complete","1"},{"value_kind",m.domain==ExpressionValueDomain::Counts?"counts":"continuous"},{"coordinate_frame",frame_text(*m.spatial_frame)},{"coordinate_sha256",m.spatial_sha256},{"external_reader",format_plugin_receipt_json(receipt.matrix.reader)},{"external_positions",external_positions_json(receipt.matrix)},{"external_store",external_store_json(receipt)}};
    Statement insert(db,"INSERT INTO metadata VALUES(?,?)");for(const auto& [key,value]:values){insert.text(1,key);insert.text(2,value);insert.step();insert.reset();}
}
std::optional<ExternalMatrixStoreReceipt> load_external_store_receipt(Database& db){
    Statement schema(db,"PRAGMA user_version");if(!schema.step())throw std::invalid_argument("Expression sidecar version absent");if(schema.number(0)!=6)return {};
    Statement rows(db,"SELECT key,value FROM metadata WHERE key IN ('external_reader','external_positions','external_store')");std::map<std::string,std::string> values;
    while(rows.step()){const auto key=rows.text(0,64);if(!values.emplace(key,rows.text(1,key=="external_positions"?4096:32768)).second)throw std::invalid_argument("Duplicate directory matrix receipt");}
    if(values.size()!=3)throw std::invalid_argument("Directory matrix receipt is incomplete");
    return external_store_receipt_value(values.at("external_reader"),values.at("external_positions"),values.at("external_store"));
}
}
#endif
