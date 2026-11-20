#include "expression_matrix_internal.hpp"
#include "expression_matrix_export.hpp"
#include "format_plugin_loader.hpp"
#include "reader_file_guard.hpp"
#include "stored_zip_write.hpp"
#include "qupathxx/file_fingerprint.hpp"
#include "qupathxx/expression_matrix_spatial.hpp"
#include "qupathxx/spatial_counts.hpp"
#include <algorithm>
#include <charconv>
#include <exception>
#include <fstream>
#include <thread>
namespace qpx {
#ifdef QUPATHXX_HAS_PROJECT
namespace {
using namespace detail::matrix;
class IndexedMatrix final:public ExpressionMatrixSource {
    ExpressionMatrixMetadata metadata_;
    std::string path_,file_hash_;
    std::shared_ptr<const FileVersion> version_;
    bool named_observations_;
    std::optional<std::uint64_t> index(const char* sql,const std::string& id,const std::atomic<bool>* c)const{detail::spatial_identifier(id);require_current(c);Database db(path_,false,64u*1024*1024,c);Statement query(db,sql);query.text(1,id);std::optional<std::uint64_t> result;if(query.step()){result=query.number(0);if(query.step())throw std::invalid_argument("Expression ID index is not unique");}db.admit(payload_bytes()+id.capacity());require_current(c);return result;}
public:
    IndexedMatrix(std::string path,std::string file_hash,ExpressionMatrixMetadata metadata,std::shared_ptr<const FileVersion> version,bool named_observations):metadata_(std::move(metadata)),path_(std::move(path)),file_hash_(std::move(file_hash)),version_(std::move(version)),named_observations_(named_observations){}
    std::vector<ExpressionObservationLabel> labels(std::uint64_t first,std::size_t count,
        std::size_t work,const std::atomic<bool>* cancelled) const {
        work_limit(work);
        range(first,count,metadata_.observations);
        require_current(cancelled);
        Database db(path_,false,work,cancelled);
        const auto live=payload_bytes()+count*(sizeof(ExpressionObservationLabel)+1024);
        db.admit(live);
        std::vector<ExpressionObservationLabel> result;
        result.reserve(count);
        Statement query(db,named_observations_?
            "SELECT idx,id,name FROM observations WHERE idx>=? AND idx<? ORDER BY idx":
            "SELECT idx,id,'' FROM observations WHERE idx>=? AND idx<? ORDER BY idx");
        query.number(1,first);
        query.number(2,first+count);
        while(query.step()) {
            workflow_checkpoint(cancelled);
            if(result.size()==count || query.number(0)!=first+result.size())
                throw std::invalid_argument("Expression observation page index differs");
            result.push_back({detail::spatial_identifier(query.text(1)),query.text(2)});
        }
        if(result.size()!=count)throw std::invalid_argument("Expression observation catalogue truncated");
        db.admit(live);
        require_current(cancelled);
        return result;
    }
    const ExpressionMatrixMetadata& metadata()const override{return metadata_;}
    const std::string& path()const override{return path_;}
    const std::string& file_sha256()const override{return file_hash_;}
    std::size_t payload_bytes()const override{std::size_t n=sizeof(*this)+path_.capacity()+file_hash_.capacity()+version_->payload_bytes()+metadata_.source_sha256.capacity()+metadata_.input_profile.capacity()+metadata_.value_domain.capacity()+metadata_.spatial_sha256.capacity()+metadata_.input_matrix.capacity()+metadata_.input_spatial.capacity();if(metadata_.spatial_frame)n+=metadata_.spatial_frame->id.capacity()+metadata_.spatial_frame->source_id.capacity();for(const auto& s:metadata_.input_sha256)n+=s.capacity();return n;}
    void require_current(const std::atomic<bool>* c)const override{workflow_checkpoint(c);no_sidecars(path_);try{const auto now=detail::workflow_file_version(path_);same_version(*version_,*now);}catch(const WorkflowInputChanged&){throw;}catch(const std::exception& e){throw WorkflowInputChanged(std::string("Expression sidecar unavailable: ")+e.what());}workflow_checkpoint(c);}
    std::vector<ExpressionFeature> feature_page(std::uint64_t first,std::size_t count,std::size_t work,const std::atomic<bool>* c)const override{
        work_limit(work);range(first,count,metadata_.features);require_current(c);Database db(path_,false,work,c);db.admit(payload_bytes()+count*(sizeof(ExpressionFeature)+1024));std::vector<ExpressionFeature> result;result.reserve(count);Statement query(db,"SELECT idx,id,name,type,sha256 FROM features WHERE idx>=? AND idx<? ORDER BY idx");query.number(1,first);query.number(2,first+count);
        while(query.step()){workflow_checkpoint(c);auto f=feature(query);if(f.index!=first+result.size() || result.size()==count)throw std::invalid_argument("Expression feature page index differs");result.push_back(std::move(f));}if(result.size()!=count)throw std::invalid_argument("Expression feature catalogue truncated");db.admit(payload_bytes()+count*(sizeof(ExpressionFeature)+1024));require_current(c);return result;
    }
    std::vector<std::string> observation_page(std::uint64_t first,std::size_t count,std::size_t work,const std::atomic<bool>* c)const override{
        work_limit(work);range(first,count,metadata_.observations);require_current(c);Database db(path_,false,work,c);db.admit(payload_bytes()+count*(sizeof(std::string)+512));std::vector<std::string> result;result.reserve(count);Statement query(db,"SELECT idx,id FROM observations WHERE idx>=? AND idx<? ORDER BY idx");query.number(1,first);query.number(2,first+count);while(query.step()){workflow_checkpoint(c);if(query.number(0)!=first+result.size() || result.size()==count)throw std::invalid_argument("Expression observation page index differs");result.push_back(detail::spatial_identifier(query.text(1)));}if(result.size()!=count)throw std::invalid_argument("Expression observation catalogue truncated");db.admit(payload_bytes()+count*(sizeof(std::string)+512));require_current(c);return result;
    }
    std::vector<ExpressionObservation> spatial_page(std::uint64_t first,std::size_t count,std::size_t work,const std::atomic<bool>* c)const override {
        work_limit(work);range(first,count,metadata_.observations);if(!metadata_.spatial_frame)throw std::invalid_argument("Expression sidecar has no embedded coordinates");require_current(c);Database db(path_,false,work,c);db.admit(payload_bytes()+count*(sizeof(ExpressionObservation)+512));
        const auto frame_sha=metadata_.spatial_frame->sha256();std::vector<ExpressionObservation> result;result.reserve(count);Statement query(db,"SELECT c.observation,o.id,c.x,c.y,c.sha256 FROM coordinates c JOIN observations o ON o.idx=c.observation WHERE c.observation>=? AND c.observation<? ORDER BY c.observation");query.number(1,first);query.number(2,first+count);
        while(query.step()){workflow_checkpoint(c);const auto i=query.number(0);if(i!=first+result.size() || result.size()==count)throw std::invalid_argument("Expression coordinate axis truncated/duplicate");ExpressionObservation row{0,detail::spatial_identifier(query.text(1)),{real_value(query.value(2)),real_value(query.value(3))}};if(coordinate_hash(i,row.id,row.position,frame_sha)!=query.text(4,64))throw std::invalid_argument("Expression coordinate row identity differs");result.push_back(std::move(row));}
        if(result.size()!=count)throw std::invalid_argument("Expression coordinate page incomplete");db.admit(payload_bytes()+count*(sizeof(ExpressionObservation)+512));require_current(c);return result;
    }
    ExpressionFeaturePage search_features(const std::string& term,std::uint64_t offset,std::size_t count,
        std::size_t work,const std::atomic<bool>* c)const override {
        work_limit(work);detail::bounded_utf8(term,256);
        if(!count || count>256 || offset>metadata_.features)throw std::invalid_argument("Invalid expression catalogue search page");
        require_current(c);Database db(path_,false,work,c);
        const auto fixed=payload_bytes()+sizeof(ExpressionFeaturePage)+term.capacity()+count*(sizeof(ExpressionFeature)+1024);
        db.admit(fixed);ExpressionFeaturePage result;result.offset=offset;
        Statement total(db,"SELECT count(*) FROM features WHERE instr(lower(id),lower(?))>0 OR instr(lower(name),lower(?))>0");
        total.text(1,term);total.text(2,term);
        if(!total.step())throw std::invalid_argument("Expression catalogue count unavailable");result.matches=total.number(0);
        if(result.matches>metadata_.features || (term.empty() && result.matches!=metadata_.features))throw std::invalid_argument("Expression catalogue search differs from source axis");
        Statement query(db,"SELECT idx,id,name,type,sha256 FROM features WHERE instr(lower(id),lower(?))>0 OR instr(lower(name),lower(?))>0 ORDER BY idx LIMIT ? OFFSET ?");
        query.text(1,term);query.text(2,term);query.number(3,count);query.number(4,offset);result.features.reserve(count);
        while(query.step()) {
            workflow_checkpoint(c);if(result.features.size()==count)throw std::invalid_argument("Expression catalogue page exceeds request");
            auto item=feature(query);
            if(item.index>=metadata_.features || (!result.features.empty() && item.index<=result.features.back().index))throw std::invalid_argument("Expression catalogue search index differs");
            result.features.push_back(std::move(item));
        }
        if(result.features.size()!=std::min<std::uint64_t>(count,offset<result.matches?result.matches-offset:0))throw std::invalid_argument("Expression catalogue search page incomplete");
        db.admit(fixed);require_current(c);return result;
    }
    std::optional<std::uint64_t> feature_index(const std::string& id,const std::atomic<bool>* c)const override{auto i=index("SELECT idx FROM features WHERE id=?",id,c);if(i && *i>=metadata_.features)throw std::invalid_argument("Expression feature lookup exceeds dimensions");return i;}
    std::optional<std::uint64_t> observation_index(const std::string& id,const std::atomic<bool>* c)const override{auto i=index("SELECT idx FROM observations WHERE id=?",id,c);if(i && *i>=metadata_.observations)throw std::invalid_argument("Expression observation lookup exceeds dimensions");return i;}
    std::vector<std::uint64_t> observation_indices(const std::vector<std::string>& ids,std::size_t work,const std::atomic<bool>* c)const override {
        work_limit(work);workflow_checkpoint(c);
        if(ids.size()>1000000)throw WorkflowCaptureLimit("Expression ID join exceeds one million observations");
        std::size_t fixed=payload_bytes();workflow_capture_charge(fixed,ids.capacity()*sizeof(std::string),work);
        workflow_capture_charge(fixed,ids.size()*sizeof(std::uint64_t),work);
        for(const auto& id:ids){detail::spatial_identifier(id);workflow_capture_charge(fixed,id.capacity(),work);}
        require_current(c);Database db(path_,false,work,c);db.admit(fixed);
        std::vector<std::uint64_t> result;result.reserve(ids.size());
        Statement query(db,"SELECT idx FROM observations WHERE id=?");
        for(const auto& id:ids) {
            workflow_checkpoint(c);query.text(1,id);
            if(!query.step())throw std::invalid_argument("Expression observation ID absent from matrix: "+id);
            const auto value=query.number(0);
            if(value>=metadata_.observations || query.step())throw std::invalid_argument("Expression observation ID index differs");
            result.push_back(value);query.reset();
        }
        db.admit(fixed);require_current(c);return result;
    }
    ExpressionSparseBlock read(const ExpressionMatrixSelection& selection,std::size_t work,const std::atomic<bool>* c)const override{
        work_limit(work);workflow_checkpoint(c);if(selection.features.empty() || selection.features.size()>4096)throw std::invalid_argument("Expression read requires1..4096 explicit features");
        std::size_t fixed=payload_bytes()+sizeof(ExpressionSparseBlock)+65536;workflow_capture_charge(fixed,selection.features.capacity()*sizeof(std::uint64_t),work);if(selection.observations)workflow_capture_charge(fixed,selection.observations->capacity()*sizeof(std::uint64_t),work);
        if(selection.observations){const auto& ids=*selection.observations;if((!ids.empty() && ids.back()>=metadata_.observations) || !std::is_sorted(ids.begin(),ids.end()) || std::adjacent_find(ids.begin(),ids.end())!=ids.end())throw std::invalid_argument("Expression cohort requires sorted unique in-range observations");}
        workflow_capture_charge(fixed,selection.features.size()*3*sizeof(std::uint64_t)+(selection.features.size()+1)*sizeof(std::uint64_t),work);auto sorted=selection.features;std::sort(sorted.begin(),sorted.end());if(sorted.back()>=metadata_.features || std::adjacent_find(sorted.begin(),sorted.end())!=sorted.end())throw std::invalid_argument("Expression feature selection is duplicate/out of range");
        require_current(c);Database db(path_,false,work,c);db.admit(fixed);ExpressionSparseBlock out;out.domain=metadata_.domain;out.source_sha256=metadata_.source_sha256;out.features=selection.features;out.offsets.reserve(out.features.size()+1);out.offsets.push_back(0);
        Statement catalogue(db,"SELECT idx,id,name,type,sha256 FROM features WHERE idx=?");Statement query(db,"SELECT observation,value FROM counts WHERE feature=? AND observation>=? AND observation<=? ORDER BY observation");
        const auto live=[&]{return fixed+(out.observation_indices.capacity()+out.counts.capacity()+out.continuous.capacity())*sizeof(std::uint64_t);};
        const auto grow=[&]{const auto capacity=out.domain==ExpressionValueDomain::Counts?out.counts.capacity():out.continuous.capacity();if(out.observation_indices.size()!=capacity)return;const auto next=std::max<std::size_t>(256,capacity*2);if(next>work/sizeof(std::uint64_t))throw WorkflowCaptureLimit("Expression sparse result exceeds budget");db.admit(live()+next*sizeof(std::uint64_t));out.observation_indices.reserve(next);db.admit(live()+next*sizeof(std::uint64_t));if(out.domain==ExpressionValueDomain::Counts)out.counts.reserve(next);else out.continuous.reserve(next);};
        for(auto id:selection.features){workflow_checkpoint(c);catalogue.number(1,id);if(!catalogue.step())throw std::invalid_argument("Selected expression feature absent");const auto f=feature(catalogue);if(catalogue.step())throw std::invalid_argument("Expression feature index not unique");catalogue.reset();GeneHash hash(f,metadata_.input_sha256[2]);
            if(!selection.observations || !selection.observations->empty()){const std::uint64_t lo=0,hi=metadata_.observations-1;query.number(1,id);query.number(2,lo);query.number(3,hi);std::optional<std::uint64_t> previous;std::size_t seen=0;
                while(query.step()){if((seen++&1023)==0){workflow_checkpoint(c);db.admit(live());}const auto observation=query.number(0),value=query.value(1);if(observation>=metadata_.observations || (previous && observation<=*previous))throw std::invalid_argument("Expression sparse observation index invalid");previous=observation;const double continuous_value=out.domain==ExpressionValueDomain::Continuous?real_value(value):0;hash.add(observation,value);if(selection.observations && !std::binary_search(selection.observations->begin(),selection.observations->end(),observation))continue;grow();out.observation_indices.push_back(observation);if(out.domain==ExpressionValueDomain::Counts)out.counts.push_back(value);else out.continuous.push_back(continuous_value);}
                query.reset();}
            if((!selection.observations || !selection.observations->empty()) && hash.finish()!=f.sha256)throw std::invalid_argument("Expression gene chunk identity differs");out.offsets.push_back(out.observation_indices.size());
        }
        Sha256 digest;text(digest,out.domain==ExpressionValueDomain::Counts?"qpx.expression-sparse-block/1":"qpx.expression-sparse-block/2");text(digest,out.source_sha256);digest.integer(selection.observations.has_value());if(selection.observations){digest.integer(selection.observations->size());for(auto id:*selection.observations)digest.integer(id);}digest.integer(out.features.size());for(auto id:out.features)digest.integer(id);for(auto offset:out.offsets)digest.integer(offset);PairHash pairs(digest);for(std::size_t i=0;i<out.observation_indices.size();++i){if((i&4095)==0)workflow_checkpoint(c);pairs.add(out.observation_indices[i],out.domain==ExpressionValueDomain::Counts?out.counts[i]:real_bits(out.continuous[i]));}pairs.flush();out.sha256=digest.finish();db.admit(live());require_current(c);return out;
    }
};
}
std::shared_ptr<const ExpressionMatrixSource> open_expression_matrix(const std::string& path,const std::string& expected,std::size_t work,std::uint64_t bytes,const std::atomic<bool>* cancelled){
    work_limit(work);if(!bytes || bytes>64ull*1024*1024*1024)throw std::invalid_argument("Expression store byte limit invalid");if(!expected.empty())digest(expected);workflow_checkpoint(cancelled);const auto input=detail::export_path(path);no_sidecars(input);detail::ReaderFileGuard guard(input);if(guard.version()->bytes>bytes)throw WorkflowCaptureLimit("Expression sidecar exceeds file byte limit");
    FileFingerprintOptions options;options.byte_limit=bytes;options.buffer_bytes=65536;const auto fingerprint=fingerprint_file(input,options,cancelled);if(!expected.empty() && fingerprint->sha256!=expected)throw WorkflowInputChanged("Expression sidecar exact file digest differs");guard.verify();Database db(input,false,work,cancelled);bool named=false;auto metadata=load_meta(db,&named,cancelled);bind_file_identity(metadata,fingerprint->sha256);db.admit(65536+input.capacity()+sizeof(IndexedMatrix));guard.verify();no_sidecars(input);return std::make_shared<const IndexedMatrix>(input,fingerprint->sha256,std::move(metadata),guard.version(),named);
}
#else
std::shared_ptr<const ExpressionMatrixSource> open_expression_matrix(const std::string&,const std::string&,std::size_t,std::uint64_t,const std::atomic<bool>*){throw std::runtime_error("Expression matrix storage requires native project/SQLite support");}
#endif

std::vector<ExpressionObservationLabel> ExpressionMatrixSource::observation_labels(std::uint64_t first,
    std::size_t count,std::size_t work,const std::atomic<bool>* cancelled) const {
#ifdef QUPATHXX_HAS_PROJECT
    if(const auto* indexed=dynamic_cast<const IndexedMatrix*>(this))return indexed->labels(first,count,work,cancelled);
#endif
    if(count>work/sizeof(ExpressionObservationLabel))throw WorkflowCaptureLimit("Observation label page exceeds budget");
    const auto rows_bytes=count*sizeof(ExpressionObservationLabel);
    auto ids=observation_page(first,count,work-rows_bytes,cancelled);
    std::vector<ExpressionObservationLabel> result;
    result.reserve(ids.size());
    for(auto& id:ids)result.push_back({std::move(id),{}});
    return result;
}

namespace {
void append_csv_id(std::string& row,const std::string& id) {
    row.push_back('"');
    for(char ch:id) {
        row.push_back(ch);
        if(ch=='"')row.push_back(ch);
    }
    row.push_back('"');
}
void append_decimal(std::string& row,double value) {
    char buffer[64];
    const auto number=std::to_chars(buffer,buffer+sizeof(buffer),value,std::chars_format::general);
    if(number.ec!=std::errc{})throw std::runtime_error("Expression table decimal conversion failed");
    row.append(buffer,number.ptr);
}
void protect_matrix_output(const ExpressionMatrixSource& source,const std::string& output,
                           const std::atomic<bool>* cancelled,const std::function<void()>& protect_project) {
    protect_project();
    source.require_current(cancelled);
    for(const auto* suffix:{"","-journal","-wal","-shm"})
        detail::guard_file_output(source.path()+suffix,"",output);
}
}

std::size_t detail::export_expression_matrix_csv(
    const ExpressionMatrixSource& source,const std::string& output,
    const std::vector<std::string>& features,const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output) {
    constexpr std::size_t file_bytes=64u*1024*1024, work_bytes=256u*1024*1024;
    if(features.empty() || features.size()>63)
        throw std::invalid_argument("CSV export requires 1 to 63 explicit feature IDs");
    const auto& metadata=source.metadata();
    if(metadata.observations>100000)
        throw WorkflowCaptureLimit("CSV export exceeds 100000 observations");
    ExpressionMatrixSelection selection;
    selection.features.reserve(features.size());
    std::string row="observation_id";
    for(const auto& id:features) {
        workflow_checkpoint(cancelled);
        if(id=="observation_id")throw std::invalid_argument("Feature ID conflicts with the CSV observation_id header");
        const auto index=source.feature_index(id,cancelled);
        if(!index)throw std::invalid_argument("Unknown expression feature ID: "+id);
        selection.features.push_back(*index);
        row.push_back(',');
        append_csv_id(row,id);
    }
    const auto destination=export_path(output);
    protect_matrix_output(source,destination,cancelled,protect_output);
    if(std::filesystem::exists(std::filesystem::u8path(destination)))
        throw WorkflowOutputExists("CSV destination already exists");
    const auto values=source.read(selection,work_bytes,cancelled);
    auto cursors=values.offsets;
    const bool counts=values.domain==ExpressionValueDomain::Counts;
    AtomicExportFile file(destination,file_bytes,cancelled);
    row.push_back('\n');
    file.write(row.data(),row.size());
    for(std::uint64_t start=0;start<metadata.observations;) {
        constexpr std::size_t page_size=128;
        const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(page_size,metadata.observations-start));
        const auto ids=source.observation_page(start,count,64u*1024*1024,cancelled);
        for(const auto& id:ids) {
            row.clear();
            append_csv_id(row,id);
            for(std::size_t f=0;f<features.size();++f) {
                row.push_back(',');
                auto& at=cursors[f];
                if(at==values.offsets[f+1] || values.observation_indices[at]!=start) {
                    row.push_back('0');
                } else if(counts) {
                    row+=std::to_string(values.counts[at++]);
                } else {
                    append_decimal(row,values.continuous[at++]);
                }
            }
            row.push_back('\n');
            file.write(row.data(),row.size());
            ++start;
        }
    }
    protect_matrix_output(source,destination,cancelled,protect_output);
    file.commit(false);
    return file.bytes();
}

namespace {
template<class Rows>
std::size_t write_position_table(const ExpressionMatrixSource& source,const CoordinateFrame& frame,
    const std::string& output,const std::atomic<bool>* cancelled,const std::function<void()>& protect_output,
    Rows rows) {
    if(!frame.image_level_zero || frame.unit!=CoordinateUnit::Pixel)
        throw std::invalid_argument("Position TSV export requires a stored level-zero image pixel frame");
    const SpatialPositionOptions limits;
    if(source.metadata().observations>limits.max_observations)
        throw WorkflowCaptureLimit("Position TSV export exceeds 100000 observations");
    const auto destination=detail::export_path(output);
    protect_matrix_output(source,destination,cancelled,protect_output);
    if(std::filesystem::exists(std::filesystem::u8path(destination)))
        throw WorkflowOutputExists("Position TSV destination already exists");
    detail::AtomicExportFile file(destination,limits.file_bytes,cancelled);
    const auto header=limits.columns[0]+"\t"+limits.columns[1]+"\t"+limits.columns[2]+"\n";
    file.write(header.data(),header.size());
    rows([&](const ExpressionObservation& observation) {
        workflow_checkpoint(cancelled);
        const auto& position=observation.position;
        if(!std::isfinite(position.x) || !std::isfinite(position.y) || position.x<0 || position.y<0)
            throw std::invalid_argument("Position TSV requires finite nonnegative pixel coordinates");
        auto row=observation.id;
        row.push_back('\t');
        append_decimal(row,position.x);
        row.push_back('\t');
        append_decimal(row,position.y);
        row.push_back('\n');
        file.write(row.data(),row.size());
    });
    protect_matrix_output(source,destination,cancelled,protect_output);
    file.commit(false);
    return file.bytes();
}
}

std::size_t detail::export_expression_matrix_positions(
    const ExpressionMatrixSource& source,const std::string& output,const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output) {
    const auto& metadata=source.metadata();
    if(!metadata.spatial_frame)
        throw std::invalid_argument("Position TSV export requires a stored level-zero image pixel frame");
    return write_position_table(source,*metadata.spatial_frame,output,cancelled,protect_output,[&](const auto& emit) {
        for(std::uint64_t start=0;start<metadata.observations;) {
            const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(128,metadata.observations-start));
            for(const auto& observation:source.spatial_page(start,count,64u*1024*1024,cancelled))emit(observation);
            start+=count;
        }
    });
}

std::size_t detail::export_expression_matrix_positions(
    const ExpressionMatrixSpatialSnapshot& snapshot,const std::string& output,const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output) {
    const auto& source=*snapshot.source();
    const auto size=snapshot.observations().size();
    if(size!=source.metadata().observations)
        throw std::invalid_argument("Position TSV requires one backed point for every matrix observation");
    return write_position_table(source,snapshot.frame(),output,cancelled,protect_output,[&](const auto& emit) {
        for(std::size_t i=0;i<size;++i)emit(snapshot.observation_in_source_order(i));
    });
}

std::size_t detail::export_expression_matrix_market(
    const ExpressionMatrixSource& source,const std::string& output,const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output,bool real) {
    const auto& metadata=source.metadata();
    if(real){
        if(metadata.domain!=ExpressionValueDomain::Continuous)
            throw std::invalid_argument("Matrix Market real export requires continuous values");
        matrix::validate_market_domain(metadata.value_domain);
    } else if(metadata.domain!=ExpressionValueDomain::Counts)
        throw std::invalid_argument("Matrix Market export requires exact integer counts");
    const auto destination=export_path(output);
    protect_matrix_output(source,destination,cancelled,protect_output);
    if(std::filesystem::exists(std::filesystem::u8path(destination)))
        throw WorkflowOutputExists("Matrix Market ZIP destination already exists");

    constexpr std::size_t work_bytes=64u*1024*1024, archive_bytes=1024u*1024*1024;
    constexpr std::size_t page_size=128;
    AtomicExportFile file(destination,archive_bytes,cancelled);
    const auto matrix=stored_zip::write_member(file,"matrix.mtx",cancelled,[&](auto& sink) {
        auto emit=[&](const std::string& row) {sink.write(row.data(),row.size());};
        emit(real?"%%MatrixMarket matrix coordinate real general\n":"%%MatrixMarket matrix coordinate integer general\n");
        if(real)emit(std::string(matrix::market_domain_comment)+metadata.value_domain+"\n");
        emit(std::to_string(metadata.features)+" "+std::to_string(metadata.observations)+" "+
             std::to_string(metadata.entries)+"\n");
        // Plan by the largest possible sparse block, with at least one feature.
        const auto block_size=std::clamp<std::uint64_t>(262144/std::max<std::uint64_t>(1,metadata.observations),1,page_size);
        std::uint64_t entries=0;
        for(std::uint64_t start=0;start<metadata.features;) {
            const auto end=start+std::min(block_size,metadata.features-start);
            ExpressionMatrixSelection selection;
            for(auto index=start;index<end;++index)selection.features.push_back(index);
            const auto block=source.read(selection,work_bytes,cancelled);
            for(std::size_t f=0;f<block.features.size();++f) {
                const auto prefix=std::to_string(block.features[f]+1)+" ";
                for(auto at=block.offsets[f];at<block.offsets[f+1];++at) {
                    if((entries++&1023)==0)workflow_checkpoint(cancelled);
                    auto row=prefix+std::to_string(block.observation_indices[at]+1)+" ";
                    if(real)append_decimal(row,block.continuous[at]);
                    else row+=std::to_string(block.counts[at]);
                    row+='\n';emit(row);
                }
            }
            start=end;
        }
        if(entries!=metadata.entries)throw WorkflowInputChanged("Matrix Market stored entry count differs");
    });
    const auto features=stored_zip::write_member(file,"features.tsv",cancelled,[&](auto& sink) {
        for(std::uint64_t start=0;start<metadata.features;) {
            const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(page_size,metadata.features-start));
            for(const auto& feature:source.feature_page(start,count,work_bytes,cancelled)) {
                const auto row=feature.id+"\t"+feature.name+"\t"+feature.type+"\n";
                sink.write(row.data(),row.size());
            }
            start+=count;
        }
    });
    const auto barcodes=stored_zip::write_member(file,"barcodes.tsv",cancelled,[&](auto& sink) {
        for(std::uint64_t start=0;start<metadata.observations;) {
            const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(page_size,metadata.observations-start));
            for(const auto& id:source.observation_page(start,count,work_bytes,cancelled)) {
                sink.write(id.data(),id.size());
                sink.write("\n",1);
            }
            start+=count;
        }
    });
    stored_zip::finish(file,std::array{matrix,features,barcodes});
    protect_matrix_output(source,destination,cancelled,protect_output);
    file.commit(false);
    return file.bytes();
}

#ifdef QUPATHXX_HAS_PROJECT
namespace {
constexpr std::size_t writer_work = 128u * 1024 * 1024;
constexpr std::size_t writer_output_limit = 4ull * 1024 * 1024 * 1024;
namespace fs = std::filesystem;

class MatrixWriterStage {
    fs::path directory_;
public:
    explicit MatrixWriterStage(const std::string& output) {
        const auto parent=fs::u8path(output).parent_path();
        std::string name=".qpx-matrix-";
        std::random_device random;
        for(unsigned i=0;i<24;++i)name+="0123456789abcdef"[random()&15];
        directory_=parent/name;
        if(!fs::create_directory(directory_))
            throw std::runtime_error("Cannot create a new matrix writer staging directory");
    }
    MatrixWriterStage(const MatrixWriterStage&)=delete;
    ~MatrixWriterStage() {
        std::error_code error;
        fs::remove(directory_/"matrix-stage",error);
        fs::remove(directory_/"order.sqlite",error);
        fs::remove(directory_,error);
    }
    fs::path encoded() const { return directory_/"matrix-stage"; }
    std::string order() const { return (directory_/"order.sqlite").u8string(); }
};

void transpose_stored_rows(const ExpressionMatrixSource& source,detail::matrix::Database& db,
                           const std::atomic<bool>* cancelled) {
    using namespace detail::matrix;
    // The staging database is disposable. Cap its storage and avoid a second copy in a rollback journal.
    db.exec("PRAGMA page_size=4096; PRAGMA max_page_count=524288; PRAGMA journal_mode=OFF;"
            "BEGIN; CREATE TABLE ordered(observation INTEGER,feature INTEGER,value BLOB,"
            "PRIMARY KEY(observation,feature)) WITHOUT ROWID;");
    std::array<unsigned char,8> value{};
    Statement insert(db,"INSERT INTO ordered VALUES(?,?,?)");
    const auto& meta=source.metadata();
    const auto page=std::clamp<std::uint64_t>(262144/meta.observations,1,128);
    std::uint64_t seen=0;
    for(std::uint64_t first=0;first<meta.features;) {
        workflow_checkpoint(cancelled);
        ExpressionMatrixSelection selection;
        const auto end=first+std::min(page,meta.features-first);
        for(auto feature=first;feature<end;++feature)selection.features.push_back(feature);
        const auto rows=source.read(selection,writer_work,cancelled);
        for(std::size_t f=0;f<rows.features.size();++f) {
            insert.number(2,rows.features[f]);
            for(auto at=rows.offsets[f];at<rows.offsets[f+1];++at) {
                if((seen&4095)==0) {
                    workflow_checkpoint(cancelled);
                    db.admit(0);
                }
                if(seen==meta.entries)throw WorkflowInputChanged("Matrix writer stored entry count exceeds source metadata");
                ++seen;
                insert.number(1,rows.observation_indices[at]);
                value=rows.domain==ExpressionValueDomain::Counts?encoded(rows.counts[at]):encoded(real_bits(rows.continuous[at]));
                insert.value(3,value);insert.step();insert.reset();
            }
        }
        first=end;
    }
    if(seen!=meta.entries)throw WorkflowInputChanged("Matrix writer stored entry count differs");
    db.exec("COMMIT");
}

qpx_reader_string_v1 writer_text(const std::string& value) { return {value.data(),value.size()}; }

struct MatrixWriterPages {
    const ExpressionMatrixSource& source;
    detail::matrix::Database& db;
    detail::matrix::Statement cursor{db,"SELECT observation,feature,value FROM ordered ORDER BY observation,feature"};
    const std::atomic<bool>* cancelled;
    const std::thread::id thread=std::this_thread::get_id();
    std::atomic<bool> wrong_thread{false};
    std::vector<ExpressionFeature> features;
    std::vector<ExpressionObservationLabel> observations;
    std::exception_ptr failure;
    std::uint64_t next_entry=0,next_feature=0,next_observation=0,next_spatial=0;

    MatrixWriterPages(const ExpressionMatrixSource& input,detail::matrix::Database& order,
                      const std::atomic<bool>* cancel) : source(input),db(order),cancelled(cancel) {}

    template<class Read>
    qpx_reader_status_v1 page(Read read) noexcept {
        if(std::this_thread::get_id()!=thread) {
            wrong_thread.store(true,std::memory_order_relaxed);
            return QPX_READER_INVALID_REQUEST;
        }
        if(failure)return QPX_READER_INVALID_REQUEST;
        try {workflow_checkpoint(cancelled);read();return QPX_READER_OK;}
        catch(const WorkflowCancelled&) {failure=std::current_exception();return QPX_READER_CANCELLED;}
        catch(...) {failure=std::current_exception();return QPX_READER_INVALID_REQUEST;}
    }
    static void require_page(std::uint64_t count,std::uint64_t limit,bool valid) {
        if(!count || count>limit || !valid)
            throw std::invalid_argument("Invalid matrix writer page request");
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL axis(void* context,std::uint32_t type,std::uint64_t first,
            std::uint64_t count,qpx_matrix_writer_axis_v1* rows) noexcept {
        auto& self=*static_cast<MatrixWriterPages*>(context);
        return self.page([&]{
            if(type==QPX_FORMAT_FEATURE_AXIS) {
                require_page(count,256,rows && first==self.next_feature);
                self.features=self.source.feature_page(first,std::size_t(count),writer_work,self.cancelled);
                for(std::size_t i=0;i<count;++i) {
                    const auto& f=self.features[i];
                    rows[i]={writer_text(f.id),writer_text(f.name),writer_text(f.type)};
                }
                self.next_feature+=count;
            } else {
                require_page(count,256,rows && type==QPX_FORMAT_OBSERVATION_AXIS && first==self.next_observation);
                self.observations=self.source.observation_labels(first,std::size_t(count),writer_work,self.cancelled);
                for(std::size_t i=0;i<count;++i)rows[i]={writer_text(self.observations[i].id),writer_text(self.observations[i].name),{}};
                self.next_observation+=count;
            }
        });
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL stored(void* context,std::uint64_t first,
            std::uint64_t count,qpx_matrix_writer_stored_v1* rows) noexcept {
        auto& self=*static_cast<MatrixWriterPages*>(context);
        return self.page([&]{
            require_page(count,4096,rows && first==self.next_entry && count<=self.source.metadata().entries-first);
            for(std::size_t i=0;i<count;++i) {
                if(!self.cursor.step())throw WorkflowInputChanged("Matrix writer ordered rows are incomplete");
                rows[i]={self.cursor.number(0),self.cursor.number(1),self.cursor.value(2)};
            }
            self.next_entry+=count;
        });
    }
    static qpx_reader_status_v1 QPX_FORMAT_CALL spatial(void* context,std::uint64_t first,
            std::uint64_t count,double* xy) noexcept {
        auto& self=*static_cast<MatrixWriterPages*>(context);
        return self.page([&]{
            require_page(count,256,xy && first==self.next_spatial);
            const auto rows=self.source.spatial_page(first,std::size_t(count),writer_work,self.cancelled);
            for(std::size_t i=0;i<count;++i) {
                xy[2*i]=rows[i].position.x;
                xy[2*i+1]=rows[i].position.y;
            }
            self.next_spatial+=count;
        });
    }
    static std::int32_t QPX_FORMAT_CALL cancellation(void* context) noexcept {
        const auto* flag=static_cast<const std::atomic<bool>*>(context);
        return flag && flag->load(std::memory_order_relaxed);
    }
};
}
#endif

detail::ExportedMatrix detail::export_expression_matrix_plugin(
    const ExpressionMatrixSource& source,const std::string& provider_id,const std::string& output,
    const std::atomic<bool>* cancelled,const std::function<void()>& protect_output) {
#ifdef QUPATHXX_HAS_PROJECT
    const auto& providers=format_plugin_catalog().providers;
    const auto found=std::find_if(providers.begin(),providers.end(),[&](const auto& entry) {
        return entry->info.domain==FormatPluginDomain::MatrixWriter && entry->info.provider_id==provider_id;
    });
    if(found==providers.end())throw std::invalid_argument("Matrix writer provider is not admitted: "+provider_id);
    const auto& provider=**found;
    const auto& meta=source.metadata();
    if(!meta.observations || meta.observations>2'000'000 || !meta.features || meta.features>2'000'000 ||
       meta.entries>50'000'000 || meta.entries>meta.observations*meta.features)
        throw WorkflowCaptureLimit("Matrix writer dimensions or stored entries exceed the export profile");
    const bool real=meta.domain==ExpressionValueDomain::Continuous;
    const auto frame=meta.spatial_frame?matrix::frame_text(*meta.spatial_frame):std::string{};
    const auto destination=export_path(output);
    protect_matrix_output(source,destination,cancelled,protect_output);
    if(fs::exists(fs::u8path(destination)))throw WorkflowOutputExists("Matrix writer destination already exists");
    MatrixWriterStage stage(destination);
    {
        matrix::Database order(stage.order(),true,16u*1024*1024,cancelled);
        transpose_stored_rows(source,order,cancelled);
        MatrixWriterPages pages(source,order,cancelled);
        const auto staging_path=stage.encoded().u8string();
        const auto value_type=real?QPX_FORMAT_CONTINUOUS_FLOAT64:QPX_FORMAT_COUNTS_UINT64;
        const qpx_matrix_writer_request_v1 request{sizeof(request),value_type,meta.observations,meta.features,
            meta.entries,writer_text(staging_path),real?writer_text(meta.value_domain):qpx_reader_string_v1{},
            writer_text(frame),{MatrixWriterPages::cancellation,const_cast<std::atomic<bool>*>(cancelled)},
            &pages,MatrixWriterPages::axis,MatrixWriterPages::stored,meta.spatial_frame?MatrixWriterPages::spatial:nullptr};
        std::array<char,4096> message{};
        qpx_reader_text_v1 error{message.data(),message.size(),0};
        qpx_reader_status_v1 status;
        {
            std::lock_guard<std::mutex> lock(provider.calls);
            workflow_checkpoint(cancelled);
            try {status=provider.matrix_writer.encode(&request,&error);}
            catch(...) {throw std::runtime_error("Matrix writer threw across its C ABI");}
        }
        workflow_checkpoint(cancelled);
        if(pages.wrong_thread.load(std::memory_order_relaxed))
            throw std::runtime_error("Matrix writer called its page source from a different thread");
        if(pages.failure)std::rethrow_exception(pages.failure);
        if(error.data!=message.data() || error.capacity!=message.size() || error.size>message.size())
            throw std::runtime_error("Matrix writer returned an invalid error buffer");
        if(status!=QPX_READER_OK) {
            const std::string reason(message.data(),std::size_t(error.size));
            bounded_utf8(reason,message.size());
            throw std::runtime_error("Matrix writer refused export: "+reason);
        }
        if(pages.next_entry!=meta.entries || pages.next_feature!=meta.features ||
           pages.next_observation!=meta.observations || pages.next_spatial!=(meta.spatial_frame?meta.observations:0))
            throw std::runtime_error("Matrix writer did not consume the complete matrix");
    }
    const auto staged_path=stage.encoded();
    if(!fs::is_regular_file(fs::symlink_status(staged_path)))
        throw std::runtime_error("Matrix writer did not create a regular staging file");
    ReaderFileGuard staged(staged_path.u8string());
    if(!staged.version()->bytes || staged.version()->bytes>writer_output_limit)
        throw WorkflowCaptureLimit("Matrix writer output is empty or exceeds 4 GiB");
    std::ifstream input(staged_path,std::ios::binary);
    if(!input)throw std::runtime_error("Cannot read staged matrix export");
    AtomicExportFile file(destination,writer_output_limit,cancelled);
    std::array<char,65536> buffer{};
    while(input.read(buffer.data(),buffer.size()) || input.gcount())
        file.write(buffer.data(),std::size_t(input.gcount()));
    if(!input.eof() || input.bad() || file.bytes()!=staged.version()->bytes)
        throw WorkflowInputChanged("Staged matrix export changed during publication");
    staged.verify();
    protect_matrix_output(source,destination,cancelled,protect_output);
    file.commit(false);
    return {file.bytes(),provider.info.implementation_sha256};
#else
    (void)source;(void)provider_id;(void)output;(void)cancelled;(void)protect_output;
    throw std::runtime_error("Matrix export requires native project/SQLite support");
#endif
}
}
