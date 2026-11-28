#include "expression_reduction_internal.hpp"
#include "expression_reduction_export_internal.hpp"
#include "expression_reduction_cli.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/project_batch.hpp"
#include "filesystem_access.hpp"
#include <fstream>
#include <sstream>
#include <iostream>
#include <chrono>
#ifdef QPX_REDUCTION_TEST_BACKEND
#include <opencv2/core.hpp>
#endif
using namespace qpx;
using J=nlohmann::json;
namespace fs=std::filesystem;
void check(bool x,const char* message){if(!x)throw std::runtime_error(message);}
template<class E=std::exception,class F>void rejects(F f){bool caught=false;try{f();}catch(const E&){caught=true;}check(caught,"Expected native reduction refusal");}
void close(double a,double b){if(std::abs(a-b)>1e-8+1e-9*std::max(std::abs(a),std::abs(b)))throw std::runtime_error("Independent reduction numeric oracle differs: "+std::to_string(a)+" vs "+std::to_string(b));}
void write(const fs::path& p,const std::string& data){std::ofstream f(p,std::ios::binary);f<<data;f.close();check(bool(f),"Write reduction fixture");}
std::string read(const fs::path& p){std::ifstream f(p,std::ios::binary);std::ostringstream out;out<<f.rdbuf();check(!f.bad(),"Read reduction artifact");return out.str();}
std::shared_ptr<const ExpressionMatrixSource> fixture(const fs::path& root,const std::string& name,std::size_t features,std::size_t observations,const std::string& entries,std::size_t count,const std::string& first_id={}){const auto folder=root/name;fs::create_directory(folder);std::ostringstream f,o;f<<"feature_id\n";o<<"observation_id\n";for(std::size_t i=0;i<features;++i)f<<"G"<<i<<'\n';for(std::size_t i=0;i<observations;++i)o<<(i==0 && !first_id.empty()?first_id:"O"+std::to_string(i))<<'\n';write(folder/"features.tsv",f.str());write(folder/"observations.tsv",o.str());write(folder/"matrix.mtx","%%MatrixMarket matrix coordinate integer general\n"+std::to_string(features)+" "+std::to_string(observations)+" "+std::to_string(count)+"\n"+entries);const auto imported=import_expression_matrix((folder/"matrix.mtx").u8string(),(folder/"features.tsv").u8string(),(folder/"observations.tsv").u8string(),(folder/"source.qmx").u8string());return open_expression_matrix(imported.path,imported.file_sha256);}
class Observed final:public ExpressionMatrixSource {
    std::shared_ptr<const ExpressionMatrixSource> parent_;
public:
    mutable std::size_t reads=0,max_features=0;
    std::atomic<bool>* cancel=nullptr;bool stale=false,malformed=false;
    explicit Observed(std::shared_ptr<const ExpressionMatrixSource> p):parent_(std::move(p)){}
    const ExpressionMatrixMetadata& metadata()const override{return parent_->metadata();}
    const std::string& path()const override{return parent_->path();}
    const std::string& file_sha256()const override{return parent_->file_sha256();}
    std::size_t payload_bytes()const override{return parent_->payload_bytes()+sizeof(*this);}
    void require_current(const std::atomic<bool>* c)const override{if(stale)throw WorkflowInputChanged("Observed stale reduction source");parent_->require_current(c);}
    std::vector<ExpressionFeature> feature_page(std::uint64_t f,std::size_t n,std::size_t w,const std::atomic<bool>* c)const override{return parent_->feature_page(f,n,w,c);}
    ExpressionFeaturePage search_features(const std::string& q,std::uint64_t f,std::size_t n,std::size_t w,const std::atomic<bool>* c)const override{return parent_->search_features(q,f,n,w,c);}
    std::vector<std::string> observation_page(std::uint64_t f,std::size_t n,std::size_t w,const std::atomic<bool>* c)const override{return parent_->observation_page(f,n,w,c);}
    std::optional<std::uint64_t> feature_index(const std::string& id,const std::atomic<bool>* c)const override{return parent_->feature_index(id,c);}
    std::optional<std::uint64_t> observation_index(const std::string& id,const std::atomic<bool>* c)const override{return parent_->observation_index(id,c);}
    std::vector<std::uint64_t> observation_indices(const std::vector<std::string>& ids,std::size_t w,const std::atomic<bool>* c)const override{return parent_->observation_indices(ids,w,c);}
    ExpressionSparseBlock read(const ExpressionMatrixSelection& s,std::size_t w,const std::atomic<bool>* c)const override{auto b=parent_->read(s,w,c);++reads;max_features=std::max(max_features,s.features.size());if(malformed)b.offsets.front()=1;if(cancel)cancel->store(true);return b;}
};
void oracle(const ExpressionReductionResult& r,const J& expected){const auto n=r.observation_ids().size(),p=r.features().size(),k=std::size_t(r.options().components);for(std::size_t f=0;f<p;++f)close(r.means()[f],expected.at("means")[f].get<double>());close(r.total_energy(),expected.at("total_energy").get<double>());for(std::size_t c=0;c<k;++c){close(r.singular_values()[c],expected.at("singular")[c].get<double>());close(r.component_energy()[c],expected.at("component_energy")[c].get<double>());}for(std::size_t i=0;i<n;++i)for(std::size_t j=0;j<n;++j){double dot=0;for(std::size_t c=0;c<k;++c)dot+=r.embedding()[i*k+c]*r.embedding()[j*k+c];close(dot,expected.at("score_gram")[i][j].get<double>());}for(std::size_t f=0;f<p;++f)for(std::size_t g=0;g<p;++g){double dot=0;for(std::size_t c=0;c<k;++c)dot+=r.loadings()[f*k+c]*r.loadings()[g*k+c];close(dot,expected.at("loading_projector")[f][g].get<double>());}}
void mutate(const fs::path& source,const fs::path& output,const std::function<void(std::string&)>& change){auto bytes=read(source);change(bytes);Sha256 h;h.update(bytes.data(),bytes.size()-64);bytes.replace(bytes.size()-64,64,h.finish());write(output,bytes);}
void exercise(const fs::path& root){
    for(const auto value:{std::uint64_t(0),std::uint64_t(INT64_MAX),std::uint64_t(INT64_MAX)+1,UINT64_MAX})
        check(detail::reduction::integer(J::parse(J(value).dump()),UINT64_MAX)==value,"Reduction integer boundary lost uint64 precision");
    for(const auto value:{J(-1),J(1.5),J("2"),J(true)})rejects([&]{detail::reduction::integer(value,UINT64_MAX);});
    rejects([&]{detail::reduction::integer(J(std::uint64_t(2)),1);});
    const auto reference=J::parse(read(fs::u8path(QPX_REDUCTION_ORACLE)));check(reference.at("schema")=="qpx.expression-reduction-oracle/1","Independent oracle schema differs");const auto rows=reference.at("raw");std::ostringstream entries;std::size_t count=0;for(std::size_t o=0;o<rows.size();++o)for(std::size_t f=0;f<4;++f){const auto v=rows[o][f].get<unsigned>();if(v){entries<<f+1<<' '<<o+1<<' '<<v<<'\n';++count;}}entries<<"2 1 0\n";++count;auto source=fixture(root,"authored",4,6,entries.str(),count);ExpressionReductionOptions options;options.features={0,1,2};
    if(!has_expression_reduction()){rejects<std::runtime_error>([&]{reduce_expression(source,options);});std::cout<<"Optional reduction backend disabled: explicit native refusal passes\n";return;}
#ifdef QPX_REDUCTION_TEST_BACKEND
    const auto global_rng=cv::theRNG().state;
#endif
    auto seen=std::make_shared<Observed>(source);const auto raw=reduce_expression(seen,options);oracle(*raw,reference.at("cases").at("raw"));close(raw->total_energy(),308);close(raw->inertia(),8);check(raw->converged() && raw->iterations()<=options.max_iterations,"Clustering did not converge within its explicit bound");for(std::size_t i=0;i<6;++i)for(std::size_t j=0;j<6;++j)check((raw->labels()[i]==raw->labels()[j])==((i<3)==(j<3)),"Known separated cluster membership differs");check(raw->peak_work_bytes()<=options.work_bytes && seen->max_features<=128 && seen->reads==raw->batches(),"Reduction sparse read/work reservation differs");
    const auto again=reduce_expression(source,options);check(raw->id()==again->id() && raw->embedding()==again->embedding() && raw->labels()==again->labels(),"Same seeded native backend did not repeat exact fitted identity");auto uncentered=options;uncentered.center=false;const auto svd=reduce_expression(source,uncentered);oracle(*svd,reference.at("cases").at("uncentered"));close(svd->total_energy(),614);check(svd->id()!=raw->id(),"Centered PCA aliases uncentered SVD");
    const auto qc=expression_qc(source);check(qc->totals()==std::vector<std::uint64_t>(6,111),"Normalization fixture lost its unselected library feature");auto normalized=normalize_expression(source,qc,{100,false});auto processed=options;processed.normalization_recipe=normalized.recipe();const auto normal=reduce_expression(source,processed);oracle(*normal,reference.at("cases").at("normalized"));check(normal->value_domain()=="library-size-normalized" && normal->value_source_sha256()!=raw->value_source_sha256(),"Explicit reduction preprocessing identity/domain differs");processed.normalization_recipe=normalize_expression(source,qc,{100,true}).recipe();const auto logged=reduce_expression(source,processed);oracle(*logged,reference.at("cases").at("log"));check(logged->value_domain()=="log1p-library-size-normalized","Log preprocessing is not explicitly labeled");
    auto one=options;one.clusters=1;close(reduce_expression(source,one)->inertia(),308);auto limited=options;limited.max_iterations=1;limited.cluster_tolerance=0;const auto stopped=reduce_expression(source,limited);check(stopped->iterations()==1 && !stopped->converged(),"Iteration-limited clustering concealed nonconvergence");auto high_seed=options;high_seed.seed=UINT64_MAX;const auto high=reduce_expression(source,high_seed);check(high->id()!=raw->id() && reduce_expression(source,high_seed)->id()==high->id(),"Full uint64 seed identity/repeatability differs");
    save_expression_reduction_archive(*high,(root/"high-seed.qpr").u8string());
    const auto high_open=open_expression_reduction_archive((root/"high-seed.qpr").u8string(),high->id());
    check(high_open->options().seed==UINT64_MAX && high_open->embedding()==high->embedding() && high_open->labels()==high->labels(),"Full uint64 seed archive round-trip changed exact arrays");
    replay_expression_reduction(source,*high_open);
    auto bad=options;bad.components=3;rejects([&]{reduce_expression(source,bad);});bad=options;bad.clusters=7;rejects([&]{reduce_expression(source,bad);});bad=options;bad.features={2,1};rejects([&]{reduce_expression(source,bad);});bad=options;bad.max_operations=1;rejects<WorkflowCaptureLimit>([&]{reduce_expression(source,bad);});bad=options;bad.max_distance_tests=1;rejects<WorkflowCaptureLimit>([&]{reduce_expression(source,bad);});bad=options;bad.work_bytes=31u*1024*1024;rejects([&]{reduce_expression(source,bad);});
    const auto constant=fixture(root,"constant",2,3,"1 1 2\n1 2 2\n1 3 2\n2 1 1\n2 2 1\n2 3 1\n",6);rejects([&]{reduce_expression(constant);});const auto duplicate=fixture(root,"duplicate",1,4,"1 3 1\n1 4 1\n",2);auto degenerate=options;degenerate.features.clear();degenerate.components=1;degenerate.clusters=3;rejects([&]{reduce_expression(duplicate,degenerate);});const auto huge=fixture(root,"precision",1,3,"1 1 9007199254740993\n1 2 1\n1 3 2\n",3);degenerate.clusters=2;rejects([&]{reduce_expression(huge,degenerate);});check(huge->read({{0},{}}).counts.front()==9007199254740993ull,"PCA precision refusal changed the original raw integer");
    const auto tie=fixture(root,"equal-singular",2,4,"1 1 2\n2 1 1\n1 2 1\n2 2 2\n2 3 1\n1 4 1\n",6);auto tied=options;tied.features.clear();const auto repeated=reduce_expression(tie,tied);close(repeated->singular_values()[0],std::sqrt(2.));close(repeated->singular_values()[1],std::sqrt(2.));check(reduce_expression(tie,tied)->id()==repeated->id(),"Repeated-singular subspace is not repeatable on the recorded backend");for(std::size_t f=0;f<2;++f)for(std::size_t g=0;g<2;++g){double value=0;for(std::size_t c=0;c<2;++c)value+=repeated->loadings()[f*2+c]*repeated->loadings()[g*2+c];close(value,f==g?1.:0.);}
    std::atomic<bool> cancelled{true};rejects<WorkflowCancelled>([&]{reduce_expression(source,options,&cancelled);});cancelled.store(false);seen->cancel=&cancelled;rejects<WorkflowCancelled>([&]{reduce_expression(seen,options,&cancelled);});seen->cancel=nullptr;cancelled.store(false);seen->stale=true;rejects<WorkflowInputChanged>([&]{reduce_expression(seen,options);});seen->stale=false;seen->malformed=true;rejects([&]{reduce_expression(seen,options);});seen->malformed=false;
    const auto model=root/"model.qpr";save_expression_reduction_archive(*raw,model.u8string());const auto opened=open_expression_reduction_archive(model.u8string(),raw->id(),64u*1024*1024);check(opened->id()==raw->id() && opened->embedding()==raw->embedding() && opened->means()==raw->means() && opened->loadings()==raw->loadings() && opened->labels()==raw->labels(),"Exact fitted arrays did not persist");replay_expression_reduction(source,*opened,64u*1024*1024);rejects<WorkflowCaptureLimit>([&]{replay_expression_reduction(source,*opened,64u*1024*1024,nullptr,1);});rejects([&]{save_expression_reduction_archive(*raw,model.u8string());});write(root/"truncated.qpr",read(model).substr(0,100));rejects([&]{open_expression_reduction_archive((root/"truncated.qpr").u8string());});mutate(model,root/"bad-label.qpr",[](auto& b){for(std::size_t i=0;i<4;++i)b[b.size()-68+i]=char(255);});rejects([&]{open_expression_reduction_archive((root/"bad-label.qpr").u8string());});rejects<WorkflowInputChanged>([&]{open_expression_reduction_archive(model.u8string(),std::string(64,'0'));});
    Project project;const auto image=project.add_document(std::make_shared<Document>(dense_image_server(Image::demo())));keep_expression_matrix(project,image,source,true);project.save_new((root/"input.qpx").u8string());const auto id=keep_expression_reduction(project,image,*raw,model.u8string());rejects<WorkflowOutputExists>([&]{keep_expression_reduction(project,image,*raw,model.u8string());});project.save_new((root/"saved.qpx").u8string());const auto saved=Project::open((root/"saved.qpx").u8string());const auto request=expression_reduction_open_request(*saved,image,id);check(request.open()->id()==id,"Saved project fitted association failed");rejects([&]{saved->save(request.archive);});fs::create_directory(root/"relocated");saved->save_new((root/"relocated/study.qpx").u8string());const auto relocated=Project::open((root/"relocated/study.qpx").u8string());const auto relocated_request=expression_reduction_open_request(*relocated,image,id);check(relocated_request.archive!=request.archive && relocated_request.open()->embedding()==raw->embedding() && read(fs::u8path(relocated_request.archive))==read(fs::u8path(request.archive)),"Owned Save As did not retain exact archive bytes/arrays");remove_expression_reduction(*relocated,image,id);check(expression_reduction_ids(*relocated,image).empty(),"Reduction removal failed");relocated->document(image)->undo();check(expression_reduction_ids(*relocated,image)==std::vector<std::string>{id},"Reduction metadata undo failed");
    {
        saved->document(image)->add_rectangle({0,0,2,2});
        const StainTransform stains({{1,0,0},{0,1,0}});
        const ProjectBatchRequest batch(*saved,stains);
        const auto output=(root/"reduction-batch").u8string();
        const auto exported=run_project_batch(batch,output);
        if(exported.saved!=1) throw std::runtime_error("Owned reduction batch failed: "+exported.error);
        const auto checkpoint=Project::open(exported.images.at(0).path);
        const auto captured=expression_reduction_open_request(*checkpoint,image,id);
        check(captured.open()->embedding()==raw->embedding(),"Batch checkpoint lost its exact owned reduction");
        check(run_project_batch(batch,output).reused==1,"Exact reduction did not reuse");
        const auto archive=detail::access_path(fs::u8path(captured.archive));
        const auto original=read(archive);
        auto damaged=original;
        damaged.back()^=1;
        write(archive,damaged);
        const auto refused=run_project_batch(batch,output);
        check(refused.failed==1 && !refused.reused && read(archive)==damaged,
              "Resume accepted or replaced a changed owned QPR");
        write(archive,original);
        check(run_project_batch(batch,output).reused==1,"Exact restored QPR could not reuse");
    }
    save_expression_embedding_csv(*raw,(root/"embedding.csv").u8string());save_expression_loadings_csv(*raw,(root/"loadings.csv").u8string());save_expression_reduction_svg(*raw,(root/"scatter.svg").u8string());check(read(root/"embedding.csv").find("\"O0\"")!=std::string::npos && read(root/"scatter.svg").find("data-index=\"5\"")!=std::string::npos && read(root/"scatter.svg").find(raw->id())!=std::string::npos,"Native exports lost IDs/plot associations");rejects([&]{save_expression_embedding_csv(*raw,(root/"embedding.csv").u8string());});rejects([&]{save_expression_reduction_svg(*raw,(root/"small.svg").u8string(),10);});check(!fs::exists(root/"small.svg"),"Failed SVG export published partial output");
#ifdef _WIN32
    const auto long_dir = root / std::string(140, 'a') / std::string(140, 'b');
    const auto physical_dir = detail::access_path(long_dir);
    fs::create_directories(physical_dir);
    const auto long_csv = long_dir / "embedding.csv";
    const auto physical_csv = detail::access_path(long_csv);
    save_expression_embedding_csv(*raw, long_csv.u8string());
    rejects<std::runtime_error>([&] { save_expression_embedding_csv(*raw, long_csv.u8string()); });
    check(read(physical_csv) == read(root / "embedding.csv"), "Long-path export changed CSV bytes");
    rejects<std::length_error>([&] {
        save_expression_reduction_svg(*raw, (long_dir / "limited.svg").u8string(), 10);
    });
    fs::remove(physical_csv);
    check(fs::is_empty(physical_dir), "Long-path export refusal left an output or temporary file");
    fs::remove(physical_dir);
    fs::remove(detail::access_path(long_dir.parent_path()));
#endif
    for (const auto kind : {detail::ReductionExport::Embedding, detail::ReductionExport::Loadings,
                            detail::ReductionExport::Plot}) {
        const auto destination = root / "guarded-export";
        unsigned calls = 0;
        const auto protect = [&] {
            if (++calls == 2)
                throw WorkflowInputChanged("Project output became protected before publication");
        };
        rejects<WorkflowInputChanged>([&] {
            detail::write_expression_reduction_export(*raw, destination.u8string(), kind,
                                                       1024 * 1024, nullptr, protect);
        });
        check(calls == 2 && !fs::exists(destination), "Guard failure published a reduction export");
        for (const auto& entry : fs::directory_iterator(root))
            check(entry.path().filename().u8string().find("guarded-export.qpx-tmp-") != 0,
                  "Guard failure left a reduction export temporary file");
    }
    const auto guarded_archive = root / "guarded-result.qpr";
    unsigned archive_checks = 0;
    rejects<WorkflowInputChanged>([&] {
        detail::write_expression_reduction_archive(*raw, guarded_archive.u8string(), options.work_bytes, nullptr, [&] {
            if (++archive_checks == 2)
                throw WorkflowInputChanged("Project archive destination became protected");
        });
    });
    check(archive_checks == 2 && !fs::exists(guarded_archive), "Guard failure published a fitted archive");
    for (const auto& entry : fs::directory_iterator(root))
        check(entry.path().filename().u8string().find("guarded-result.qpr.qpx-tmp-") != 0,
              "Guard failure left a fitted archive temporary file");
    auto single_options=options;single_options.components=1;const auto single=reduce_expression(source,single_options);save_expression_reduction_svg(*single,(root/"one-component.svg").u8string());check(read(root/"one-component.svg").find("One-component fit; vertical coordinate is zero")!=std::string::npos,"One-component plot falsely labels a second component");
    const auto escaped_source=fixture(root,"xml-text",4,6,entries.str(),count,"O<0&");const auto escaped=reduce_expression(escaped_source,options);save_expression_reduction_svg(*escaped,(root/"escaped.svg").u8string());check(read(root/"escaped.svg").find("O&lt;0&amp;")!=std::string::npos,"SVG identifier escaping differs");const auto control_source=fixture(root,"xml-control",4,6,entries.str(),count,std::string("O")+char(1));const auto control=reduce_expression(control_source,options);rejects<std::invalid_argument>([&]{save_expression_reduction_svg(*control,(root/"invalid-xml.svg").u8string());});check(!fs::exists(root/"invalid-xml.svg"),"Invalid XML identifier published an unreadable plot");
    J spec={{"schema","qpx.expression-reduction-spec/1"},{"method","centered-pca"},{"features",{"G0","G1","G2"}},{"clusters",2},{"seed",7}};write(root/"spec.json",spec.dump());std::vector<std::string> argv{"batch","--reduce-expression",(root/"input.qpx").u8string(),(root/"cli.qpx").u8string(),"--image",std::to_string(image),"--matrix",source->metadata().source_sha256,"--spec",(root/"spec.json").u8string()};check(detail::expression_reduction_cli(argv,cancelled)==0,"Native reduction CLI creation failed");rejects<WorkflowOutputExists>([&]{detail::expression_reduction_cli(argv,cancelled);});const auto cli_project=Project::open((root/"cli.qpx").u8string());const auto cli_ids=expression_reduction_ids(*cli_project,image);check(cli_ids.size()==1,"Native CLI fitted result association absent");for(const auto* command:{"--verify-expression-reduction","--replay-expression-reduction"})check(detail::expression_reduction_cli({"batch",command,(root/"cli.qpx").u8string(),"--image",std::to_string(image),"--record",cli_ids[0]},cancelled)==0,"Native CLI open/replay failed");check(detail::expression_reduction_cli({"batch","--export-expression-reduction",(root/"cli.qpx").u8string(),(root/"cli-scatter.svg").u8string(),"--image",std::to_string(image),"--record",cli_ids[0],"--plot"},cancelled)==0,"Native CLI plot export failed");
    std::ostringstream wide_entries;for(std::size_t i=0;i<2000;++i){wide_entries<<"1 "<<i+1<<' '<<(i<1000?100:1)+i%5<<'\n'<<"2 "<<i+1<<' '<<(i<1000?1:100)+i%7<<'\n';}const auto wide=fixture(root,"batched",500,2000,wide_entries.str(),4000);auto observed=std::make_shared<Observed>(wide);ExpressionReductionOptions bounded;bounded.seed=123;const auto broad=reduce_expression(observed,bounded);bounded.work_bytes=64u*1024*1024;const auto different=reduce_expression(wide,bounded);check(broad->id()==different->id() && broad->batches()!=different->batches() && observed->max_features<=128 && broad->peak_work_bytes()<=256u*1024*1024,"Different bounded sparse batches changed fitted scientific identity");
#ifdef QPX_REDUCTION_TEST_BACKEND
    check(cv::theRNG().state==global_rng,"Native PCA/clustering mutated OpenCV global RNG");
#endif
    write(root/"control.json",J{{"matrix",source->metadata().source_sha256},{"image",image},{"raw_record",raw->id()},{"cli_record",cli_ids[0]}}.dump(2));std::cout<<"A03 fixture directory: "<<root.u8string()<<'\n';
}
void real(const std::string& input,const fs::path& output){
    check(has_expression_reduction(),"Real route requires admitted native algebra backend");fs::create_directory(output);const auto project=Project::open(input);const auto image=project->active_image();const auto matrix_ids=expression_matrix_ids(*project,image);check(matrix_ids.size()==1,"Real route needs one explicit raw matrix");const auto source=reopen_expression_matrix(*project,image,matrix_ids[0]);check(source->metadata().features==32285 && source->metadata().observations==2702,"Real reduction source is not the retained full matrix");const auto normalizations=expression_normalization_ids(*project,image,matrix_ids[0]);check(!normalizations.empty(),"Reuse an admitted A01 normalization record instead of deriving a projected library");J features=J::array();for(const auto& f:source->feature_page(0,512))features.push_back(f.id);J spec={{"schema","qpx.expression-reduction-spec/1"},{"method","centered-pca"},{"features",features},{"normalization",normalizations[0]},{"components",4},{"clusters",4},{"seed",123},{"max_iterations",200}};write(output/"spec.json",spec.dump(2));ExpressionReductionWorkflowOptions options;options.image=image;options.matrix_id=matrix_ids[0];options.spec_path=(output/"spec.json").u8string();const auto result=run_expression_reduction(input,(output/"saved.qpx").u8string(),options);check(result->features().size()==512 && result->observation_ids().size()==2702 && result->value_domain()=="log1p-library-size-normalized","Real reduction domain/feature/observation identity differs");const auto k=result->options().components;for(std::size_t a=0;a<k;++a)for(std::size_t b=0;b<k;++b){double dot=0;for(std::size_t f=0;f<512;++f)dot+=result->loadings()[f*k+a]*result->loadings()[f*k+b];close(dot,a==b?1.:0.);}save_expression_embedding_csv(*result,(output/"embedding.csv").u8string());save_expression_loadings_csv(*result,(output/"loadings.csv").u8string());save_expression_reduction_svg(*result,(output/"scatter.svg").u8string());options.matrix_id.clear();options.spec_path.clear();options.record_id=result->id();options.work_bytes=64u*1024*1024;const auto replay=open_project_expression_reduction((output/"saved.qpx").u8string(),options,true);check(replay->id()==result->id() && replay->embedding()==result->embedding() && replay->labels()==result->labels(),"Real stored arrays/replay identity differs");write(output/"real.json",J{{"source_features",32285},{"selected_features",512},{"observations",2702},{"components",4},{"clusters",4},{"record",result->id()},{"source",result->source_sha256()},{"value_source",result->value_source_sha256()},{"seed",123},{"converged",result->converged()},{"iterations",result->iterations()},{"batches",result->batches()},{"peak_work_bytes",result->peak_work_bytes()},{"operations",result->operations()},{"distance_tests",result->distance_tests()},{"scope","Engineering reduction over an explicit512-gene selection; no biological labels/DE or whole-transcriptome selection claim"}}.dump(2));std::cout<<"Real native PCA/clustering:512 selected of32285 source features;2702 observations; exact archive/labels/seeded replay and native scatter export pass\n";
}
int main(int argc,char** argv){try{if(!has_expression_matrix_storage()){std::cout<<"Native matrix storage disabled\n";return 0;}if(argc==3){real(argv[1],fs::u8path(argv[2]));return 0;}if(argc!=1)throw std::invalid_argument("Expected no arguments or REAL_PROJECT NEW_EVIDENCE_DIRECTORY");const auto root=fs::current_path()/("reduction-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));fs::create_directory(root);exercise(root);std::cout<<"Native sparse PCA/SVD, independent oracle, deterministic clustering, bounded cancel/stale, exact archives/owned project replay and native CLI/CSV/SVG pass\n";}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
