#include "qupathxx/qupath_project.hpp"
#include "qupathxx/tma.hpp"
#include "../qupath_saved_data.hpp"
#include <filesystem>
#include <fstream>
#include <chrono>
#include <iostream>
using namespace qpx;
void check(bool value) {if(!value)throw std::runtime_error("QuPath project check failed");}
template<class F>void rejects(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("missing import refusal");}
#include "class_project_checks.hpp"
#include "qupath_polygon_checks.hpp"
int main() {
    try {
        if(!has_project() || !has_interchange()) {rejects([]{preview_qupath_project("missing.qpproj");});std::cout<<"QuPath project capability disabled and refused\n";return 0;}
        polygon_walk_checks();
        const auto fixture=std::filesystem::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-project-0.7.0/project/data/1/data.qpdata";
        std::ifstream input(fixture,std::ios::binary);check(bool(input));
        const std::string data(std::istreambuf_iterator<char>(input),{});
        const auto decoded=detail::decode_qupath_saved_data(data);
        check(decoded.issues.empty() && decoded.server_metadata.find("\"value\":0.25")!=std::string::npos &&
              decoded.server_metadata.find("\"value\":0.5")!=std::string::npos);
        check(decoded.geojson.find("56f6bd47-e267-456a-a2d0-cfb01922135c")!=std::string::npos);
        for(const auto n:{std::size_t(0),std::size_t(4),std::size_t(27),data.size()/2,data.size()-1})rejects([&]{detail::decode_qupath_saved_data(data.substr(0,n));});
        auto appended=data;appended.push_back(char(0x70));rejects([&]{detail::decode_qupath_saved_data(appended);});
        std::atomic<bool> cancelled{true};rejects([&]{detail::decode_qupath_saved_data(data,&cancelled);});
        std::cout<<"Native QuPath saved-data geometry, calibration, truncation, trailing bytes and cancellation passed\n";
        const auto tma_fixture=std::filesystem::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-saved-tma-0.7.0/project/data";
        auto saved=[&](int entry) {std::ifstream f(tma_fixture/std::to_string(entry)/"data.qpdata",std::ios::binary);check(bool(f));return std::string(std::istreambuf_iterator<char>(f),{});};
        const auto tma=detail::decode_qupath_saved_data(saved(1));check(tma.issues.empty() && tma.tma_cores.size()==6);
        std::size_t missing=0;for(const auto& [uuid,core]:tma.tma_cores) {check(uuid.size()==36 && core->grid_info()->rows()==2 && core->grid_info()->columns()==3);missing+=core->missing();}check(missing==2);
        const auto legacy=detail::decode_qupath_saved_data(saved(2));bool legacy_case=false;for(const auto& [uuid,core]:legacy.tma_cores)legacy_case|=core->case_id()==u8"legacy \u03b1";check(legacy_case);
        for(int entry=3;entry<=8;++entry)rejects([&]{detail::decode_qupath_saved_data(saved(entry));});
        std::cout<<"Native saved TMA grid: identity slots, missing/case state, legacy fallback and membership refusal passed\n";
        const auto root=std::filesystem::temp_directory_path()/("qpx-import-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(root);
        {std::ofstream f(root/"source.ppm",std::ios::binary);f<<"P6\n2 2\n255\n";for(int i=0;i<12;++i) f.put(char(i));}
        {std::ofstream f(root/"project.qpproj");f<<R"({"version":"0.7.0","images":[{"entryID":1,"imageName":"native","serverBuilder":{"builderType":"uri","providerClassName":"qupath.lib.images.servers.imageio.ImageIoImageServerBuilder","uri":"file:source.ppm","args":[],"metadata":{"width":2,"height":2}}}]})";}
        const auto preview=preview_qupath_project((root/"project.qpproj").u8string());
        check(preview->images().size()==1 && preview->images()[0].available && preview->issues().empty() && !preview->consumed());
        const auto project=preview->import_new((root/"native.qpxproj").u8string());
        check(preview->consumed() && project->images().size()==1);
        check(Project::open((root/"native.qpxproj").u8string())->document(1)->metadata().width==2);
        rejects([&]{preview->import_new((root/"twice.qpxproj").u8string());});check(!std::filesystem::exists(root/"twice.qpxproj"));

        const auto damaged_project=root/"damaged.qpproj";
        {std::ofstream f(damaged_project);f<<R"({"version":"0.7.0","images":[{"entryID":1,"imageName":"intact","serverBuilder":{"builderType":"uri","providerClassName":"qupath.lib.images.servers.imageio.ImageIoImageServerBuilder","uri":"file:source.ppm"}},{"entryID":2,"imageName":"damaged","serverBuilder":{"builderType":"uri","providerClassName":"qupath.lib.images.servers.imageio.ImageIoImageServerBuilder","uri":"file:source.ppm"}}]})";}
        const auto damaged_data=root/"data/2/data.qpdata";
        std::filesystem::create_directories(damaged_data.parent_path());
        {std::ofstream f(damaged_data,std::ios::binary);f.write(data.data(),4);}
        try {
            preview_qupath_project(damaged_project.u8string());
            throw std::runtime_error("damaged saved data permitted preview");
        } catch(const std::invalid_argument& error) {
            const std::string message=error.what();
            check(message.find("QuPath image entry 2 (damaged)")!=std::string::npos &&
                  message.find("missing data-file version")!=std::string::npos);
        }

        if(has_tiff()) {
            namespace fs=std::filesystem;
            const auto original=fixture.parent_path().parent_path().parent_path();
            const auto exchange=root/"malformed-exchange";
            fs::copy(original,exchange,fs::copy_options::recursive);
            const auto index=exchange/"qupathxx-exchange/index.json";
            std::string manifest;
            {
                std::ifstream f(index,std::ios::binary);
                check(bool(f));
                manifest.assign(std::istreambuf_iterator<char>(f),{});
            }
            const std::string field="\"pixel_width_um\": 0.7,";
            const auto position=manifest.find(field);
            check(position!=std::string::npos);
            manifest.erase(position,field.size());
            {std::ofstream f(index,std::ios::binary);f<<manifest;check(bool(f));}
            const auto sources=original.parent_path()/"sources";
            try {
                preview_qupath_project((exchange/"project.qpproj").u8string(),
                    {{"1",(sources/fs::u8path(u8"slide \u03b1.ome.tif")).u8string()},
                     {"2",(sources/"gray.ome.tif").u8string()}});
                throw std::runtime_error("missing exchange calibration permitted preview");
            } catch(const std::invalid_argument& error) {
                const std::string message=error.what();
                check(message.find("QuPath image entry 2 (Gray specimen)")!=std::string::npos &&
                      message.find("pixel_width_um")!=std::string::npos);
            }
        }

        const auto moved=root/"moved";
        const auto original=moved/"old"/"slide.ppm";
        const auto relocated=moved/"slide.ppm";
        const auto relocated_project=moved/"project.qpproj";
        std::filesystem::create_directories(original.parent_path());
        std::filesystem::copy_file(root/"source.ppm",relocated);
        {std::ofstream f(relocated_project);f<<R"({"version":"0.7.0","uri":"file:old/project.qpproj","images":[{"entryID":1,"imageName":"relocated","serverBuilder":{"builderType":"uri","providerClassName":"qupath.lib.images.servers.imageio.ImageIoImageServerBuilder","uri":"file:old/slide.ppm","args":[],"metadata":{"width":2,"height":2}}}]})";}
        const auto relocated_preview=preview_qupath_project(relocated_project.u8string());
        check(relocated_preview->issues().empty() && relocated_preview->images().at(0).source_path==relocated.u8string());
        const auto explicit_preview=preview_qupath_project(relocated_project.u8string(),{{"1",relocated.u8string()}});
        std::filesystem::copy_file(relocated,original);
        const auto stale_output=moved/"stale-relocation.qpx";
        try {
            relocated_preview->import_new(stale_output.u8string());
        } catch(const std::exception& error) {
            check(std::string(error.what()).find("appeared since review")!=std::string::npos);
        }
        if(relocated_preview->consumed() || std::filesystem::exists(stale_output))
            throw std::runtime_error("Held relocation review accepted an original source that reappeared");
        const auto current=preview_qupath_project(relocated_project.u8string());
        check(current->issues().empty() && current->images().at(0).source_path==original.u8string());
        check(current->observed_inputs_sha256()!=relocated_preview->observed_inputs_sha256());
        const auto explicit_project=explicit_preview->import_new((moved/"explicit-source.qpx").u8string());
        check(explicit_project->images().at(0).source_path==relocated.u8string());

        auto stale=preview_qupath_project((root/"project.qpproj").u8string());
        {std::ofstream f(root/"source.ppm",std::ios::binary|std::ios::app);f.put('x');}
        rejects([&]{stale->import_new((root/"stale.qpxproj").u8string());});check(!std::filesystem::exists(root/"stale.qpxproj") && !stale->consumed());
        class_project_checks(root);
        std::filesystem::remove_all(root);
        std::cout<<"QuPath project native preview, source guards, new publication and replay refusal passed\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
