#include "fluorescence_cli.hpp"
#include "qupathxx/fluorescence_cell_objects.hpp"
#include "qupathxx/fluorescence_display.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/project_source.hpp"
#include "qupathxx/object_properties.hpp"
#include "quantitative_tiff_fixture.hpp"
#include "label_mask_fixture.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iostream>
#include <string_view>
using namespace qpx;
namespace fs=std::filesystem;
void check(bool v){if(!v)throw std::runtime_error("Fluorescence CLI check failed");}
std::string bytes(const fs::path& p){std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
struct Capture {std::ostringstream out,err;std::streambuf *o=std::cout.rdbuf(out.rdbuf()),*e=std::cerr.rdbuf(err.rdbuf());~Capture(){std::cout.rdbuf(o);std::cerr.rdbuf(e);}};
template<class F>void rejects(F f){try{f();}catch(const std::invalid_argument&){return;}throw std::runtime_error("Expected argument refusal");}
std::string report_run_sha256(const std::string& report) {
    constexpr std::string_view key = "\"run_sha256\":\"";
    const auto at = report.find(key);
    check(at != std::string::npos);
    const auto start = at + key.size();
    check(report.find('"', start) == start + 64);
    return report.substr(start, 64);
}

void check_display_profile(const fs::path& root, Project& project, Document& doc, const std::string& image,
    const std::vector<std::string>& detect_args, const std::string& baseline_run, std::atomic<bool>& cancel) {
    auto display = capture_fluorescence_display_profile(doc);
    const auto default_sha = display.sha256();
    const auto command = "--inspect-fluorescence-display";
    const auto plain_bytes = bytes(fs::u8path(detect_args[2]));
    {
        Capture log;
        check(detail::fluorescence_cli({"batch", command, detect_args[2], "--image", image}, cancel) == 0);
        const auto report = log.out.str();
        check(log.err.str().empty() && report.find("\"schema\":\"qpx.fluorescence-display-cli/1\"") != std::string::npos &&
            report.find("\"state\":\"display-profile\"") != std::string::npos &&
            report.find("\"persisted\":false") != std::string::npos &&
            report.find("\"profile_sha256\":\"" + default_sha + '"') != std::string::npos &&
            report.find("\"has_icc_profile\":false") != std::string::npos && report.find("\"icc_profile\":null") != std::string::npos);
    }
    check(bytes(fs::u8path(detect_args[2])) == plain_bytes);

    display.icc_profile = IccProfileDescriptor{
        "8168bc1d891cbb70efa8c92e69f4d4a7b651d556200dca1df3fff9c162fe098f", 252,
        "2.1.0", "mntr", "RGB ", "XYZ ", 1, "QuPathXX scope", "custom"};
    display.working_color_space = "icc-source";
    auto& lut = display.channels[0];
    lut.channel_name = "DNA \"marker\"";
    lut.display_min = -0.0;
    lut.display_max = 1200;
    lut.gamma = 2.0;
    lut.lut_name = "log1p";
    lut.color_rgb = 0x00ff00u;
    lut.opacity = 0.5;
    lut.excitation_nm = 488;
    display.channels[1].visible = false;
    const auto digest = set_fluorescence_display_profile(doc, display);
    const auto with_display = root / "with-display.qpx";
    project.save_new(with_display.u8string());
    const auto display_bytes = bytes(with_display);
    {
        Capture log;
        check(detail::fluorescence_cli({"batch", command, with_display.u8string(), "--image", image}, cancel) == 0);
        const auto report = log.out.str();
        const auto expected_icc = "\"icc_profile\":{\"byte_size\":252,\"color_space\":\"RGB \","
            "\"description\":\"QuPathXX scope\",\"pcs\":\"XYZ \",\"profile_class\":\"mntr\",\"profile_sha256\":\"" +
            display.icc_profile->profile_sha256 + "\",\"rendering_intent\":1,\"source_layout\":\"custom\",\"version\":\"2.1.0\"}";
        check(log.err.str().empty() && report.find("\"persisted\":true") != std::string::npos &&
            report.find("\"profile_sha256\":\"" + digest + '"') != std::string::npos &&
            report.find("\"value_domain\":\"original-channel-samples\"") != std::string::npos &&
            report.find("\"working_color_space\":\"icc-source\"") != std::string::npos &&
            report.find("\"has_icc_profile\":true") != std::string::npos && report.find(expected_icc) != std::string::npos);
        check(report.find("\"channels\":[{\"channel_index\":0,\"channel_name\":\"DNA \\\"marker\\\"\",\"color_rgb\":65280,"
            "\"display_max\":1200.0000000000000,\"display_min\":-0.0000000000000000,\"emission_nm\":null,"
            "\"excitation_nm\":488.00000000000000,\"gamma\":2.0000000000000000,\"lut_name\":\"log1p\","
            "\"opacity\":0.50000000000000000,\"visible\":true},{\"channel_index\":1,") != std::string::npos &&
            report.find("\"visible\":false}") != std::string::npos);
    }
    auto detect = detect_args;
    detect[2] = with_display.u8string();
    detect[3] = (root / "result-with-display.qpx").u8string();
    {
        Capture log;
        check(detail::fluorescence_cli(detect, cancel) == 0 && report_run_sha256(log.out.str()) == baseline_run);
    }
    check(bytes(with_display) == display_bytes);
}

void check_verified_source(const fs::path& root,std::atomic<bool>& cancel) {
    const auto source=root/"verified.tif",input=root/"verified.qpx",output=root/"refused.qpx";
    qpx_test::label_mask_fixture(source,{23,23,23,23});
    {
        Project project;
        const auto image=project.add_tiff_image(source.u8string(),{});
        project.apply_source_review(project.review_source_verification(image,*fingerprint_file(source.u8string())));
        project.save_new(input.u8string());
    }
    const auto original=bytes(input);
    qpx_test::label_mask_fixture(source,{99,99,99,99});
    Capture log;
    check(detail::fluorescence_cli({"batch","--detect-fluorescence",input.u8string(),output.u8string(),
        "--image","1","--channels","1","--threshold","50","--record-only"},cancel)==1);
    check(log.out.str().empty() && log.err.str().find("differs from saved source verification")!=std::string::npos &&
          !fs::exists(output) && bytes(input)==original);
}
int main(){try{
    std::atomic<bool> cancel{false};check(!detail::fluorescence_cli({"batch","--unrelated"},cancel));
    rejects([&]{detail::fluorescence_cli({"batch","--detect-fluorescence"},cancel);});
    rejects([&]{detail::fluorescence_cli({"batch","--inspect-fluorescence-display","project.qpx"},cancel);});
    if(!has_project() || !has_tiff()){std::cout<<"Fluorescence CLI: optional project/TIFF disabled\n";return 0;}
    const auto root=fs::current_path()/("fluorescence-cli-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));check(fs::create_directory(root));
    const auto input=root/"input.qpx",source=root/"source.tif",output=root/"result.qpx";qpx_test::raw_pixel_tiff_fixture(source,15,9);
    Project project;const auto image=project.add_tiff_image(source.u8string(),{});auto doc=project.document(image);const auto roi=doc->add_rectangle({1,1,12,7},"ROI");
    project.apply_source_review(project.review_source_verification(image,*fingerprint_file(source.u8string())));
    project.save_new(input.u8string());const auto original=bytes(input),pixels=bytes(source);
    std::vector<std::string> args={"batch","--detect-fluorescence",input.u8string(),output.u8string(),"--image",std::to_string(image),"--roi",std::to_string(roi),"--channels","2","--threshold","100","--expansion","1.5","--context","0"};
    if(!has_geos())args.push_back("--record-only");
    std::string baseline_run;
    {Capture log;check(detail::fluorescence_cli(args,cancel)==0);check(log.err.str().empty() && log.out.str().find("\"state\":\"saved\"")!=std::string::npos && log.out.str().find("\"cells\":1")!=std::string::npos);baseline_run=report_run_sha256(log.out.str());}
    const auto saved=bytes(output);auto reopened=Project::open(output.u8string());auto restored=reopened->document(image);const auto records=fluorescence_cell_record_ids(*restored);check(records.size()==1 && bytes(input)==original && bytes(source)==pixels);
    if(has_geos()){check(restored->object_count()==2);const auto cell=restored->annotation(roi+1);check(cell.kind==ObjectKind::Cell && cell.properties->measurements().at("fluorescence.nucleus.C0.sum")==1541);}
    std::vector<std::string> verify={"batch","--verify-fluorescence",output.u8string(),"--image",std::to_string(image),"--record",records[0]};
    {Capture log;check(detail::fluorescence_cli(verify,cancel)==0 && log.out.str().find("\"state\":\"verified\"")!=std::string::npos);}
    {Capture log;check(detail::fluorescence_cli({"batch","--list-fluorescence",output.u8string(),"--image",std::to_string(image)},cancel)==0 && log.out.str().find(records[0])!=std::string::npos);}
    {Capture log;check(detail::fluorescence_cli(args,cancel)==1);}check(bytes(output)==saved);
    for(const auto& target:{input,source,fs::path(input.u8string()+"-journal")}){auto bad=args;bad[3]=target.u8string();Capture log;check(detail::fluorescence_cli(bad,cancel)==1);}check(bytes(input)==original && bytes(source)==pixels);
    auto empty=args;empty[3]=(root/"empty.qpx").u8string();empty[11]="10000";empty.push_back("--record-only");if(!has_geos())empty.pop_back();
    {Capture log;check(detail::fluorescence_cli(empty,cancel)==0 && log.out.str().find("\"cells\":0")!=std::string::npos);}
    auto cancelled=args;cancelled[3]=(root/"cancelled.qpx").u8string();cancel=true;{Capture log;check(detail::fluorescence_cli(cancelled,cancel)==130);}cancel=false;check(!fs::exists(cancelled[3]));
    auto limited=args;limited[3]=(root/"limited.qpx").u8string();limited.insert(limited.end(),{"--save-snapshot-bytes","1"});{Capture log;check(detail::fluorescence_cli(limited,cancel)==1);}check(!fs::exists(limited[3]));
    const auto cropped=root/"channel-crop.qpx";
    {Capture log;check(detail::fluorescence_cli({"batch","--detect-fluorescence",input.u8string(),cropped.u8string(),"--image",std::to_string(image),"--first-channel","1","--channels","1","--segmentation-channel","0","--x","1","--y","1","--width","12","--height","7","--threshold","200","--expansion","1.5","--context","0","--record-only"},cancel)==0);}
    auto crop_doc=Project::open(cropped.u8string())->document(image);const auto crop_id=fluorescence_cell_record_ids(*crop_doc).at(0);const auto crop_request=replay_fluorescence_cell_record(*crop_doc,crop_id);const auto crop_run=detect_fluorescence_cells(crop_request);
    check(crop_request.object_id()==0 && crop_request.core_region().first_channel==1 && crop_request.core_region().channels==1 && crop_request.core_region().region.x==1 && crop_request.options().segmentation_channel==0 && crop_run->raster().measurements.at(0).nucleus.channels.at(0).sum==2941 && crop_doc->object_count()==1);
    for(const auto& extra:std::vector<std::vector<std::string>>{{"--width","0"},{"--channels","0"},{"--first-channel","-1"},{"--threshold","inf"}}){auto bad=std::vector<std::string>{"batch","--detect-fluorescence",input.u8string(),(root/"invalid.qpx").u8string(),"--image",std::to_string(image)};bad.insert(bad.end(),extra.begin(),extra.end());rejects([&]{detail::fluorescence_cli(bad,cancel);});}check(!fs::exists(root/"invalid.qpx"));
    for(const auto& extra:std::vector<std::vector<std::string>>{{"--threshold","nan"},{"--image","1"},{"--width","3"},{"--method","otsu"},{"--unexpected","1"}}){auto bad=args;bad.insert(bad.end(),extra.begin(),extra.end());rejects([&]{detail::fluorescence_cli(bad,cancel);});}
    verify.back()="unknown";{Capture log;check(detail::fluorescence_cli(verify,cancel)==1);}check(bytes(output)==saved);
    check_display_profile(root, project, *doc, std::to_string(image), args, baseline_run, cancel);
    check_verified_source(root,cancel);
    std::cout<<"Fluorescence CLI: native detect/list/replay, exact raw facts, empty record, protected inputs, no overwrite, budgets and cancellation passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
