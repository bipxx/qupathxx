#include "qupathxx/qupath_project.hpp"
#include "qupathxx/registration.hpp"
#include "qupathxx/region_export.hpp"
#include "qupathxx/tma.hpp"
#include "qupathxx/object_properties.hpp"
#include "qupathxx/ome_zarr.hpp"
#include "qupathxx/image_data_properties.hpp"
#include "../qupath_axis_calibration.hpp"
#include "../qupath_saved_data.hpp"
#include "../sha256.hpp"
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <string_view>
#include <nlohmann/json.hpp>
using namespace qpx;
void check(bool value) {if(!value)throw std::runtime_error("QuPath project check failed");}
template<class F>void rejects(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("missing import refusal");}
#include "class_project_checks.hpp"
#include "qupath_polygon_checks.hpp"
void ome_tiff_series_project_checks(const std::filesystem::path& root,bool cropped=false) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    const auto fixtures=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures";
    const auto fixture=fixtures/(cropped?"qupath-cropped-tiff-project-0.7.0":"qupath-ome-tiff-series-0.7.0");
    const auto manifest=fixture/"project/project.qpproj";
    const auto source=fixtures/"qupath-ome-tiff-series-0.7.0/scenes.ome.tif";
    const auto output=root/"series.qpxproj";
    Json references;
    std::ifstream(fixture/"reference.json")>>references;
    const auto preview=preview_qupath_project(manifest.u8string(),{{"1",source.u8string()},{"2",source.u8string()}});
    check(preview->issues().empty() && preview->images().size()==2 && references.size()==2);
    preview->import_new(output.u8string());
    auto project=Project::open(output.u8string());
    const auto verify=[&] {
        for(std::size_t i=0;i<references.size();++i) {
            const auto& ref=references.at(i);
            const auto& image=preview->images().at(i);
            check(image.available && image.reader=="tiff" && image.source_id==ref.at("entry") &&
                  image.source_object_ids==std::vector<std::string>{ref.at("annotation_id").get<std::string>()} &&
                  image.imported_object_ids.size()==1);
            const auto doc=project->document(image.native_id);
            const auto server=doc->server();
            const auto view=server->tiff_view();
            const auto raw=server->raw_metadata();
            const auto width=ref.at("width").get<std::int64_t>(),height=ref.at("height").get<std::int64_t>();
            const auto pitch=ref.at("pitch").get<std::array<double,2>>();
            check(view && view->series==ref.at("series").get<std::uint32_t>() && raw &&
                  raw->width==width && raw->height==height && raw->channels==1 && raw->sample_type==SampleType::UInt16);
            check(bool(view->crop)==cropped);
            if(cropped) {
                const auto& c=*view->crop;
                check(Json::array({c.x,c.y})==ref.at("origin") && c.width==width && c.height==height &&
                      c.source_width==31 && c.source_height==23);
                check(tiff_view_encode(*view).rfind("qpx.tiff-view/4\n",0)==0);
                RawRegionRequest padded;
                padded.region={-1,-1,0,2,2};
                check(server->read_raw(padded).valid()==std::vector<std::uint8_t>{0,0,0,1});
                const auto rgba=server->read_region(padded.region);
                check(rgba.bytes()[3]==0 && rgba.bytes()[7]==0 && rgba.bytes()[11]==0 && rgba.bytes()[15]==255);
                auto other=*view;
                other.crop->x+=1;
                rejects([&]{server->with_tiff_view(other);});
            }
            check(raw->pixel_width_um==pitch[0] && raw->pixel_height_um==pitch[1] &&
                  doc->pixel_width_um()==pitch[0] && doc->pixel_height_um()==pitch[1]);
            RawRegionRequest request;
            request.region={0,0,0,width,height};
            const auto pixels=server->read_raw(request);
            const auto& samples=std::get<std::vector<std::uint16_t>>(pixels.storage());
            check(samples.size()==std::size_t(width*height) && pixels.valid().size()==samples.size() &&
                  std::all_of(pixels.valid().begin(),pixels.valid().end(),[](auto v){return v==1;}));
            std::vector<std::uint8_t> bytes;
            bytes.reserve(2*samples.size());
            for(auto value:samples) {
                bytes.push_back(static_cast<std::uint8_t>(value));
                bytes.push_back(static_cast<std::uint8_t>(value>>8));
            }
            Sha256 digest;
            digest.update(bytes.data(),bytes.size());
            check(digest.finish()==ref.at("u16le_sha256"));
            const auto annotation=doc->annotation(image.imported_object_ids.at(0));
            const auto bounds=annotation.bounds();
            check(doc->object_count()==1 && annotation.name==ref.at("name") &&
                  Json::array({bounds.x,bounds.y,bounds.width,bounds.height})==ref.at("bounds") &&
                  annotation.properties && annotation.properties->measurements().at("Reviewed area")==ref.at("area"));
        }
    };
    verify();
    const auto relocated=root/"relocated.ome.tif";
    fs::copy_file(source,relocated);
    for(const auto& image:preview->images())project->relink(image.native_id,relocated.u8string());
    const auto relinked=root/"series-relinked.qpxproj";
    project->save_new(relinked.u8string());
    project=Project::open(relinked.u8string());
    for(const auto& image:project->images())check(fs::equivalent(fs::u8path(image.source_path),relocated));
    verify();
    const auto image=preview->images().back().native_id;
    auto display=*project->document(image)->server()->tiff_view();
    display.upper={50000,50000,50000};
    project->set_tiff_view(image,display);
    const auto adjusted=root/"series-display.qpxproj";
    project->save_new(adjusted.u8string());
    const auto receipt=Json::parse(export_project_display_region_with_receipt(adjusted.u8string(),image,
        {0,0,0,3,2},(root/"series-display.pam").u8string()));
    const auto& saved_view=receipt.at("view");
    check(saved_view.at("upper")==display.upper && saved_view.at("series")==display.series);
    if(cropped) {
        const auto& crop=saved_view.at("crop");
        check(crop==Json{{"x",6},{"y",3},{"width",19},{"height",16},{"source_width",31},{"source_height",23}});
        ProjectRawRegionExportOptions options;
        options.region.bundle=true;
        options.region.with_validity=true;
        options.region.request.region={1,2,0,3,2};
        options.region.full_width=options.region.full_height=false;
        const auto output=root/"series-crop.zip";
        const auto raw=export_project_raw_region(adjusted.u8string(),image,output.u8string(),options);
        const auto report=Json::parse(raw_region_export_report_json(raw));
        const auto verified=Json::parse(verify_raw_region_bundle(output.u8string()));
        check(verified.at("region")==report && report.at("valid_pixels")==6);
        check(report.at("x")==1 && report.at("y")==2);
        auto coordinates=report.at("project_crop");
        check(coordinates.at("view")==tiff_view_encode(display));
        coordinates.erase("view");
        check(coordinates==crop);
    } else check(!saved_view.contains("crop"));
    std::cout<<"QuPath OME-TIFF "<<(cropped?"crop":"series")<<": exact samples, calibration and annotations after relink\n";
}

void cropped_tiff_review_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    const auto fixtures=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures";
    const auto source=fixtures/"qupath-ome-tiff-series-0.7.0/scenes.ome.tif";
    const auto original=fixtures/"qupath-cropped-tiff-project-0.7.0/project/project.qpproj";
    nlohmann::json data;
    std::ifstream(original)>>data;
    data["images"][0]["serverBuilder"]["region"]["x"]=31;
    data["images"][1]["serverBuilder"]["region"]["t"]=1;
    const auto manifest=root/"invalid-crops.qpproj";
    {std::ofstream file(manifest);file<<data;}
    const auto preview=preview_qupath_project(manifest.u8string(),{{"1",source.u8string()},{"2",source.u8string()}});
    check(preview->images().size()==2 && preview->issues().size()==2);
    for(const auto& image:preview->images())check(!image.available);
    check(preview->issues()[0].code=="unsupported_builder" && preview->issues()[0].message.find("crop bounds")!=std::string::npos);
    check(preview->issues()[1].code=="unsupported_builder" && preview->issues()[1].message.find("default plane")!=std::string::npos);
    const auto output=root/"unsupported-crop.qpxproj";
    rejects([&]{preview->import_new(output.u8string());});
    rejects([&]{preview->import_new(output.u8string(),true);});
    check(!fs::exists(output) && !preview->consumed());
    std::cout<<"QuPath TIFF crops: explicit review issue and refused publication for unsupported coordinate frames\n";
}

void ngff_project_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    const auto fixture=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-ngff-project-0.7.0";
    const auto manifest=fixture/"project/project.qpproj";
    const auto store=fixture/"source.ome.zarr";
    const auto preview=preview_qupath_project(manifest.u8string());
    check(preview->issues().empty() && preview->images().size()==1);
    const auto& image=preview->images().front();
    check(image.available && image.reader=="ome-zarr" && image.objects==3 &&
          fs::equivalent(fs::u8path(image.source_path),store));
    nlohmann::json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    const auto output=root/"ngff.qpxproj";
    const auto imported=preview->import_new(output.u8string());
    const auto reopened=Project::open(output.u8string());
    check(!reopened->images().at(0).embedded && reopened->images().at(0).reader=="ome-zarr");
    for(const auto& project:{imported,reopened}) {
        const auto doc=project->document(image.native_id);
        check(doc->object_count()==3 && !doc->pixel_width_um() && !doc->pixel_height_um());
        const auto server=doc->server();
        const auto raw=server->raw_metadata();
        check(raw && raw->width==48 && raw->height==32 && raw->sample_type==SampleType::UInt16 &&
              raw->pixel_width_um==0.25 && raw->pixel_height_um==0.5);
        RawRegionRequest request;request.region={0,0,0,48,32};
        const auto pixels=server->read_raw(request);
        const auto& samples=std::get<std::vector<std::uint16_t>>(pixels.storage());
        check(samples.size()==48*32);
        for(std::size_t i=0;i<samples.size();++i)check(samples[i]==i*17+1 && pixels.valid()[i]==1);
        const auto object=[&](const nlohmann::json& uuid) {
            const auto id=uuid.get<std::string>();
            const auto found=std::find(image.source_object_ids.begin(),image.source_object_ids.end(),id);
            check(found!=image.source_object_ids.end());
            return doc->annotation(image.imported_object_ids.at(found-image.source_object_ids.begin()));
        };
        for(const auto& row:reference) {
            const auto tile=object(row.at("id"));
            check(tile.parent_id==object(row.at("parent")).id && tile.name==row.at("name") &&
                  tile.geometry.area()==row.at("area").get<double>());
        }
    }
    const auto copy=root/"change.ome.zarr";
    fs::copy(store,copy,fs::copy_options::recursive);
    const auto pending=preview_qupath_project(manifest.u8string(),{{"1",copy.u8string()}});
    const auto inside=copy/"inside.qpxproj";
    rejects([&]{pending->import_new(inside.u8string());});
    check(!pending->consumed() && !fs::exists(inside));
    {std::ofstream chunk(copy/"0/0.0",std::ios::binary|std::ios::app);chunk.put('x');check(bool(chunk));}
    const auto stale=root/"stale-ngff.qpxproj";
    rejects([&]{pending->import_new(stale.u8string());});
    check(!pending->consumed() && !fs::exists(stale));
    const auto reviewed_again=preview_qupath_project(manifest.u8string(),{{"1",copy.u8string()}});
    check(reviewed_again->observed_inputs_sha256()!=pending->observed_inputs_sha256());
    std::cout<<"QuPath NGFF directory: URI, exact samples and hierarchy on reopen, protected output and stale review passed\n";
}
void tile_project_checks(const std::filesystem::path& root) {
    using Json=nlohmann::json;
    const auto fixture=std::filesystem::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-tile-project-0.7.0";
    const auto preview=preview_qupath_project((fixture/"project/project.qpproj").u8string());
    check(preview->images().size()==1 && preview->issues().empty());
    const auto& image=preview->images().front();
    check(image.available && image.objects==3 && image.source_object_ids.size()==3 && image.imported_object_ids.size()==3);
    std::map<std::string,std::uint64_t> ids;
    for(std::size_t i=0;i<image.source_object_ids.size();++i)
        check(ids.emplace(image.source_object_ids[i],image.imported_object_ids[i]).second);
    Json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    const auto output=root/"tiles.qpxproj";
    const auto imported=preview->import_new(output.u8string());
    const auto reopened=Project::open(output.u8string());
    for(const auto& project:{imported,reopened}) {
        const auto doc=project->document(image.native_id);
        check(doc->object_count()==3 && doc->pixel_width_um()==0.7 && doc->pixel_height_um()==0.8);
        for(const auto& row:reference) {
            const auto object=doc->annotation(ids.at(row.at("id").get<std::string>()));
            const auto parent=doc->annotation(ids.at(row.at("parent").get<std::string>()));
            check(object.kind==ObjectKind::Detection && !object.nucleus && object.plane==ObjectPlane(-1,0,0));
            check(parent.kind==ObjectKind::Annotation && parent.name=="Review area" && object.parent_id==parent.id);
            check(object.name==row.at("name") && object.class_name==row.at("classification"));
            const auto bounds=object.bounds();
            check(Json::array({bounds.x,bounds.y,bounds.width,bounds.height})==row.at("bounds") &&
                  object.geometry.area()==row.at("area").get<double>());
            const auto expected=object.name=="Rectangle tile" ? Roi::rectangle({3,4,6,5}) :
                Roi::polygon({{13,6},{20,7},{15,13}});
            check(object.geometry.equals(expected));
            check(object.properties && object.properties->metadata().at("Review")=="synthetic" &&
                  object.properties->metadata().at("qpx.qupath.source-object-type/1")==
                      "qupath.lib.objects."+row.at("kind").get<std::string>() &&
                  object.properties->measurements().at("Synthetic intensity")==row.at("value").get<double>());
        }
    }
    std::cout<<"Saved QuPath tiles: exact ROI, source UUID mapping, metadata, measurements and parent replay passed\n";
}
void workflow_project_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    using V=ImageDataValue;
    const auto fixture=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-workflow-project-0.7.0";
    const auto preview=preview_qupath_project((fixture/"project/project.qpproj").u8string());
    check(preview->images().size()==2 && preview->images()[0].available && preview->images()[1].available);
    check(preview->issues().size()==1 && preview->issues()[0].code=="workflow_dropped" &&
          preview->issues()[0].message.find("non-string map key")!=std::string::npos);
    const auto path=root/"saved-workflow.qpxproj";
    rejects([&]{preview->import_new(path.u8string());});
    check(!fs::exists(path) && !preview->consumed());
    const auto imported=preview->import_new(path.u8string(),true);
    const auto reopened=Project::open(path.u8string());
    Json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    const auto& script=reference.at(0);
    const auto& source_parameters=script.at("parameters");
    V::List scales;
    for(const auto& scale:source_parameters.at("scales"))scales.push_back(V{scale.get<double>()});
    V parameters{V::Map{{"enabled",V{source_parameters.at("enabled").get<bool>()}},
        {"count",V{source_parameters.at("count").get<std::int64_t>()}},{"scales",V{std::move(scales)}}}};
    const auto& plugin=reference.at(1);
    V::Map plugin_fields{{"script_after",V{}}};
    for(const auto* key:{"kind","name","plugin_class","arguments","script_before"})
        plugin_fields.emplace(key,V{plugin.at(key).get<std::string>()});
    const V script_value{V::Map{{"kind",V{script.at("kind").get<std::string>()}},
        {"name",V{script.at("name").get<std::string>()}},{"parameters",std::move(parameters)},
        {"script",V{script.at("script").get<std::string>()}}}};
    const V custom{std::string("workflow fixture")};
    const ImageDataProperties expected(V::Map{{"case",custom},
        {"qpx.qupath.workflow-history/1",V{V::List{script_value,V{std::move(plugin_fields)}}}}});
    const ImageDataProperties unsupported(V::Map{{"case",custom}});
    for(const auto& project:{imported,reopened}) {
        const auto supported_doc=project->document(preview->images().at(0).native_id);
        const auto unsupported_doc=project->document(preview->images().at(1).native_id);
        check(supported_doc->image_data_properties() && supported_doc->image_data_properties()->equals(expected));
        check(unsupported_doc->image_data_properties() && unsupported_doc->image_data_properties()->equals(unsupported));
        check(!supported_doc->image_analysis_settings() && supported_doc->object_count()==0);
    }
    const auto legacy=fixture.parent_path()/"qupath-saved-data-0.7.0/project/data/2/data.qpdata";
    std::ifstream input(legacy,std::ios::binary);
    check(bool(input));
    const auto decoded=detail::decode_qupath_saved_data(std::string(std::istreambuf_iterator<char>(input),{}));
    check(decoded.issues.empty() && decoded.data_properties);
    const auto& old_steps=std::get<V::List>(decoded.data_properties->values().at("qpx.qupath.workflow-history/1").value);
    const auto& type_step=std::get<V::Map>(old_steps.front().value);
    check(std::get<std::string>(type_step.at("name").value)=="Set image type");
    const auto& type_parameters=std::get<V::Map>(type_step.at("parameters").value);
    const auto& image_type=std::get<V::Map>(type_parameters.at("Image type").value);
    check(std::get<std::string>(image_type.at("enum_class").value)=="qupath.lib.images.ImageData$ImageType" &&
          std::get<std::string>(image_type.at("constant").value)=="BRIGHTFIELD_H_E");
    std::cout<<"Saved QuPath workflow: ordered inert steps, exact typed parameters, loss review and reopen passed\n";
}

void line_project_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    const auto fixture=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-line-project-0.7.0";
    const auto preview=preview_qupath_project((fixture/"project/project.qpproj").u8string());
    check(preview->images().size()==1 && preview->issues().empty());
    const auto& image=preview->images().front();
    check(image.available && image.objects==3 && image.source_object_ids.size()==3 && image.imported_object_ids.size()==3);
    std::map<std::string,std::uint64_t> ids;
    for(std::size_t i=0;i<image.source_object_ids.size();++i)
        check(ids.emplace(image.source_object_ids[i],image.imported_object_ids[i]).second);
    Json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    const auto pitch=reference.at("pitch").get<std::array<double,2>>();
    const auto output=root/"saved-lines.qpxproj";
    const auto imported=preview->import_new(output.u8string());
    const auto reopened=Project::open(output.u8string());
    for(const auto& project:{imported,reopened}) {
        const auto doc=project->document(image.native_id);
        check(doc->object_count()==3 && doc->pixel_width_um()==pitch[0] && doc->pixel_height_um()==pitch[1]);
        for(const auto& row:reference.at("lines")) {
            const auto object=doc->annotation(ids.at(row.at("id").get<std::string>()));
            const auto p=row.at("points").get<std::array<std::array<double,2>,2>>();
            const auto axes=row.at("plane").get<std::array<int,3>>();
            const auto expected=Roi::polyline({{p[0][0],p[0][1]},{p[1][0],p[1][1]}});
            const auto length_um=row.at("length_um").get<double>();
            const auto parent=row.contains("parent")?ids.at(row.at("parent").get<std::string>()):0;
            check(object.kind==ObjectKind::Annotation && object.name==row.at("name") && object.class_name==row.at("classification"));
            check(object.geometry.kind()==RoiKind::Polyline && object.geometry.equals(expected));
            check(object.plane==ObjectPlane(axes[0],axes[1],axes[2]) && object.parent_id==parent);
            check(object.properties && object.properties->metadata().at("Review")=="synthetic length" &&
                  object.properties->measurements().at("Saved length um")==length_um);
            check(std::abs(object.geometry.scaled_length(pitch[0],pitch[1])-length_um)<=length_um*1e-12);
        }
    }
    std::cout<<"Saved QuPath lines: exact ordered endpoints, default and tracked planes, parent and calibrated length passed\n";
}

void transformed_project_checks(const std::filesystem::path& root,bool flips=false) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    const auto require=[](bool condition,const char* detail) {
        if(!condition)throw std::runtime_error(std::string("Transformed TIFF project: ")+detail);
    };
    const auto fixtures=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures";
    const std::string profile=flips?"flipped":"rotated";
    const auto fixture=fixtures/("qupath-"+profile+"-project-0.7.0");
    const auto source=fixtures/"qupath-project-0.7.0"/"sources"/fs::u8path(u8"slide \u03b1.ome.tif");
    const std::map<std::string,std::string> overrides{{"1",source.u8string()},{"2",source.u8string()},{"3",source.u8string()}};
    const auto manifest=fixture/"project/project.qpproj";
    const auto preview=preview_qupath_project(manifest.u8string(),overrides);
    require(preview->images().size()==3 && preview->issues().empty(),"preview reported a loss");
    const auto output=root/(profile+".qpxproj");
    const auto imported=preview->import_new(output.u8string());
    const auto reopened=Project::open(output.u8string());
    auto original=open_tiff(source.u8string());
    RawRegionRequest original_request;
    original_request.region={0,0,0,original->metadata().width,original->metadata().height};
    original_request.channels=3;
    const auto original_raw=original->read_raw(original_request);
    const auto& original_values=std::get<std::vector<std::uint8_t>>(original_raw.storage());
    const auto original_width=original_raw.width(),original_height=original_raw.height();
    const auto original_view=tiff_view_encode(*original->tiff_view());
    require(original_view.rfind("qpx.tiff-view/1\n",0)==0 && tiff_view_encode(tiff_view_decode(original_view))==original_view,"unrotated view codec changed");
    const Document unrotated(original);
    require(image_coordinate_frame(unrotated,"image").source_id!=image_coordinate_frame(*reopened->document(2),"image").source_id,"registration aliases an unrotated frame");
    Json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    check(reference.size()==3);
    for(std::uint32_t entry=1;entry<=3;++entry)for(const auto& project:{imported,reopened}) {
        const auto turn=flips?(entry==1?0u:2u):entry;
        const bool reflect=flips && entry!=3;
        const auto doc=project->document(entry);
        const auto& expected=reference.at(entry-1);
        const auto image=project->images().at(entry-1);
        require(!image.embedded && fs::equivalent(fs::u8path(image.source_path),source),"source link differs");
        require(doc->metadata().width==expected.at("width") && doc->metadata().height==expected.at("height"),"canvas shape differs");
        require(doc->pixel_width_um()==expected.at("x_um").get<double>() && doc->pixel_height_um()==expected.at("y_um").get<double>(),"saved calibration differs");
        require(doc->metadata().pixel_width_um==doc->pixel_width_um() && doc->metadata().pixel_height_um==doc->pixel_height_um(),"raw source calibration differs");
        const auto bounds=expected.at("bounds").get<std::array<int,4>>();
        const auto annotations=doc->annotations();
        require(annotations.size()==1 && annotations[0].name==(flips?"Reflected-frame rectangle":"Rotated-frame rectangle") &&
                annotations[0].geometry.equals(Roi::rectangle({double(bounds[0]),double(bounds[1]),double(bounds[2]),double(bounds[3])})),"saved ROI differs");
        const auto server=doc->server();
        const auto view=server->tiff_view();
        check(view && view->quarter_turns_clockwise==turn && view->reflect_x==reflect);
        const auto saved_view=tiff_view_encode(*view);
        check(saved_view.rfind(reflect?"qpx.tiff-view/3\n":"qpx.tiff-view/2\n",0)==0 &&
              tiff_view_encode(tiff_view_decode(saved_view))==saved_view);
        require(image_coordinate_frame(unrotated,"image").source_id!=image_coordinate_frame(*doc,"image").source_id,
                "registration aliases an untransformed frame");
        auto changed=*view;changed.quarter_turns_clockwise=0;changed.reflect_x=false;
        rejects([&]{server->with_tiff_view(changed);});
        rejects([&]{doc->set_tiff_view(changed);});
        RawRegionRequest request;
        request.region={bounds[0],bounds[1],0,bounds[2],bounds[3]};request.channels=3;
        const auto display=server->read_region(request.region);
        const auto raw=server->read_raw(request);
        const auto& values=std::get<std::vector<std::uint8_t>>(raw.storage());
        const auto qupath=expected.at("rgb").get<std::vector<std::uint8_t>>();
        require(values==qupath,"raw pixels differ from QuPath");
        for(int y=0;y<bounds[3];++y)for(int x=0;x<bounds[2];++x) {
            const auto tx=bounds[0]+x,ty=bounds[1]+y;
            const auto cx=flips?(entry==2?tx:original_width-1-tx):
                          turn==1?ty:original_width-1-(turn==2?tx:ty);
            const auto cy=flips?(entry==1?ty:original_height-1-ty):
                          turn==3?tx:original_height-1-(turn==1?tx:ty);
            const auto i=std::size_t(y*bounds[2]+x);
            const auto j=std::size_t(cy*original_width+cx);
            check(raw.valid()[i]==1 && display.bytes()[i*4+3]==255);
            for(std::size_t c=0;c<3;++c)check(values[i*3+c]==original_values[j*3+c] && values[i*3+c]==display.bytes()[i*4+c]);
        }
    }
    const auto replacement=root/(profile+"-moved.ome.tif");
    fs::copy_file(source,replacement);
    const RegionRequest crop{3,5,0,7,9};
    const auto expected_pixels=reopened->document(1)->server()->read_region(crop).bytes();
    reopened->relink(1,replacement.u8string());
    const auto relinked=root/(profile+"-relinked.qpxproj");
    reopened->save_new(relinked.u8string());
    const auto moved=Project::open(relinked.u8string());
    require(fs::equivalent(fs::u8path(moved->images().front().source_path),replacement) &&
            moved->document(1)->server()->read_region(crop).bytes()==expected_pixels,"relink changed pixels or lost the replacement path");
    Json malformed;
    std::ifstream(manifest)>>malformed;
    malformed["images"][0]["serverBuilder"][flips?"flip":"rotation"]=flips?"DIAGONAL":"ROTATE_45";
    const auto bad=root/("invalid-"+profile)/"project.qpproj";
    fs::create_directory(bad.parent_path());
    std::ofstream(bad)<<malformed;
    const auto refused=preview_qupath_project(bad.u8string(),overrides);
    check(!refused->images().front().available && refused->issues().front().code=="unsupported_builder");
    std::cout<<"QuPath "<<profile<<" TIFF views: exact display/raw crops, calibrated ROI, linked reopen and invalid transform refusal passed\n";
}
void nested_tiff_project_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    const auto fixtures=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures";
    const auto fixture=fixtures/"qupath-nested-tiff-project-0.7.0";
    const auto manifest=fixture/"project/project.qpproj";
    const auto source=fixtures/"qupath-project-0.7.0"/"sources"/fs::u8path(u8"slide \u03b1.ome.tif");
    Json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    const auto preview=preview_qupath_project(manifest.u8string());
    if(!preview->issues().empty())throw std::runtime_error(preview->issues().front().message);
    check(preview->images().size()==5 && reference.size()==5);
    const auto output=root/"nested-tiff.qpxproj";
    const auto imported=preview->import_new(output.u8string());
    const auto reopened=Project::open(output.u8string());
    constexpr std::array<unsigned,5> turns{1,3,0,0,3};
    constexpr std::array<bool,5> reflect{true,true,true,false,false};
    const auto verify=[&](const Project& project,std::uint32_t id) {
        const auto doc=project.document(id);
        const auto& expected=reference.at(id-1);
        const auto view=doc->server()->tiff_view();
        check(view && view->quarter_turns_clockwise==turns[id-1] && view->reflect_x==reflect[id-1]);
        if(id==4)check(tiff_view_encode(*view).rfind("qpx.tiff-view/1\n",0)==0);
        const auto width=expected.at("width").get<int>(),height=expected.at("height").get<int>();
        check(doc->metadata().width==width && doc->metadata().height==height);
        check(doc->pixel_width_um()==expected.at("x_um").get<double>() && doc->pixel_height_um()==expected.at("y_um").get<double>());
        check(doc->metadata().pixel_width_um==doc->pixel_width_um() && doc->metadata().pixel_height_um==doc->pixel_height_um());
        const auto bounds=expected.at("bounds").get<std::array<double,4>>();
        const auto annotations=doc->annotations();
        check(annotations.size()==1 && annotations[0].name=="Nested-transform rectangle" &&
              annotations[0].geometry.equals(Roi::rectangle({bounds[0],bounds[1],bounds[2],bounds[3]})));
        RawRegionRequest request;
        request.region={0,0,0,width,height};request.channels=3;
        const auto raw=doc->server()->read_raw(request);
        const auto& values=std::get<std::vector<std::uint8_t>>(raw.storage());
        Sha256 digest;digest.update(values.data(),values.size());
        if(digest.finish()!=expected.at("rgb_sha256"))
            throw std::runtime_error("Nested TIFF pixels differ from QuPath for entry "+std::to_string(id));
    };
    for(std::uint32_t id=1;id<=5;++id) {
        check(fs::equivalent(fs::u8path(reopened->images().at(id-1).source_path),source));
        verify(*imported,id);
        verify(*reopened,id);
    }
    const auto replacement=root/"nested-tiff-moved.ome.tif";
    fs::copy_file(source,replacement);
    reopened->relink(2,replacement.u8string());
    const auto relinked=root/"nested-tiff-relinked.qpxproj";
    reopened->save_new(relinked.u8string());
    const auto moved=Project::open(relinked.u8string());
    check(fs::equivalent(fs::u8path(moved->images().at(1).source_path),replacement));
    verify(*moved,2);

    Json project;
    std::ifstream(manifest)>>project;
    auto& intermediate=project["images"][0]["serverBuilder"]["builder"];
    const auto width=intermediate["metadata"]["width"];
    intermediate["metadata"]["width"]=99;
    const auto malformed_directory=root/"nested-tiff-invalid";
    fs::create_directory(malformed_directory);
    const auto bad=malformed_directory/"project.qpproj";
    std::ofstream(bad)<<project;
    const std::map<std::string,std::string> overrides{{"1",source.u8string()},{"2",source.u8string()},
        {"3",source.u8string()},{"4",source.u8string()},{"5",source.u8string()}};
    const auto refused=preview_qupath_project(bad.u8string(),overrides);
    check(!refused->images().front().available && refused->issues().size()==1 &&
          refused->issues().front().message.find("inner transformed project builder")!=std::string::npos);
    intermediate["metadata"]["width"]=width;
    intermediate["rotation"]="ROTATE_45";
    std::ofstream(bad)<<project;
    const auto invalid=preview_qupath_project(bad.u8string(),overrides);
    check(!invalid->images().front().available && invalid->issues().size()==1 &&
          invalid->issues().front().code=="unsupported_builder");
    std::cout<<"Nested QuPath TIFF views: five full RGB digests, saved ROI, calibration, relink and inner refusals passed\n";
}

void extended_migration_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    using V=ImageDataValue;
    const auto fixtures=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures";
    const auto fixture=fixtures/"qupath-extended-migration-0.7.0";
    const auto source=(fixtures/"qupath-ome-tiff-series-0.7.0/scenes.ome.tif").u8string();
    Json reference;
    std::ifstream(fixture/"reference.json")>>reference;
    const auto preview=preview_qupath_project((fixture/"project/project.qpproj").u8string(),{{"1",source},{"2",source}});
    if(!preview->issues().empty())throw std::runtime_error(preview->issues().front().message);
    check(preview->images().size()==2 && reference.size()==2);
    const auto output=(root/"extended-migration.qpxproj").u8string();
    const auto imported=preview->import_new(output);

    const auto str=[](const char* value) {return V{std::string(value)};};
    const V tree{V::Map{{"alpha",V{1.25}},{"tags",V{V::List{str("core"),str("edge")}}}}};
    const V::List history{
        V{V::Map{{"kind",str("saved_classifier")},{"name",str("Run tumor classifier")},
                 {"classifier_path",str("classifiers/tumor.json")}}},
        V{V::Map{{"kind",str("plugin")},{"name",str("Legacy plugin step")},
                 {"plugin_class",str("qupath.lib.plugins.workflow.Workflow")},
                 {"arguments",str(R"({"threshold":0.5})")},{"script_before",str("println 'before'")},
                 {"script_after",str("println 'after'")}}},
        V{V::Map{{"kind",str("script")},{"name",str("Sorted parameters")},{"parameters",tree},
                 {"script",str("println 'inert'")}}}
    };
    const ImageDataProperties expected(V::Map{
        {"tree",tree},{"sync_map",V{V::Map{{"k",str("v")}}}},{"sync_list",V{V::List{str("x"),str("y")}}},
        {"sync_linked",V{V::List{str("p"),str("q")}}},{"qpx.qupath.workflow-history/1",V{history}}
    });

    const auto verify=[&](const Project& project) {
        for(std::size_t i=0;i<reference.size();++i) {
            const auto& ref=reference.at(i);
            const auto& image=preview->images().at(i);
            check(image.available && image.reader=="tiff" && image.source_id==ref.at("entry") &&
                  image.name==ref.at("name") && image.objects==2);
            const auto doc=project.document(image.native_id);
            const auto server=doc->server();
            const auto view=server->tiff_view();
            check(view && view->series==ref.at("series").get<std::uint32_t>() && view->z==0 && view->t==0);
            if(i==0) {
                check(view->crop && *view->crop==TiffCanvasCrop{7,4,14,12,31,23} &&
                      view->quarter_turns_clockwise==0 && !view->reflect_x);
                const auto properties=doc->image_data_properties();
                check(properties && properties->equals(expected));
            } else check(!view->crop && view->quarter_turns_clockwise==1 && view->reflect_x);

            const auto width=ref.at("width").get<std::int64_t>(),height=ref.at("height").get<std::int64_t>();
            const auto pitch=ref.at("pitch").get<std::array<double,2>>();
            const auto raw=server->raw_metadata();
            check(raw && raw->width==width && raw->height==height && raw->channels==1 &&
                  raw->sample_type==SampleType::UInt16 && doc->metadata().width==width && doc->metadata().height==height);
            check(raw->pixel_width_um==pitch[0] && raw->pixel_height_um==pitch[1] &&
                  doc->pixel_width_um()==pitch[0] && doc->pixel_height_um()==pitch[1]);
            RawRegionRequest request;
            request.region={0,0,0,width,height};
            const auto pixels=server->read_raw(request);
            const auto& samples=std::get<std::vector<std::uint16_t>>(pixels.storage());
            check(samples.size()==std::size_t(width*height) && pixels.valid().size()==samples.size() &&
                  std::all_of(pixels.valid().begin(),pixels.valid().end(),[](auto v){return v==1;}));
            Sha256 digest;
            for(auto sample:samples) {
                const std::uint8_t bytes[]{static_cast<std::uint8_t>(sample),static_cast<std::uint8_t>(sample>>8)};
                digest.update(bytes,sizeof(bytes));
            }
            check(digest.finish()==ref.at("u16le_sha256"));

            check(doc->object_count()==2 && image.source_object_ids.size()==2 && image.imported_object_ids.size()==2);
            std::map<std::string,std::uint64_t> ids;
            for(std::size_t j=0;j<image.source_object_ids.size();++j)
                check(ids.emplace(image.source_object_ids[j],image.imported_object_ids[j]).second);
            std::vector<Annotation> objects;
            for(const auto& obj:ref.at("objects")) {
                const auto annotation=doc->annotation(ids.at(obj.at("id").get<std::string>()));
                const auto bounds=annotation.bounds();
                check(annotation.name==obj.at("name") && annotation.geometry.area()==obj.at("area").get<double>() &&
                      Json::array({bounds.x,bounds.y,bounds.width,bounds.height})==obj.at("bounds"));
                objects.push_back(annotation);
            }
            const auto& first=objects.at(0);
            const auto& second=objects.at(1);
            check(first.kind==ObjectKind::Annotation && first.parent_id==0);
            if(i==0) {
                const auto parts=first.geometry.polygon_parts();
                check(first.geometry.kind()==RoiKind::MultiPolygon && parts.size()==2 &&
                      parts[0].holes.size()==1 && parts[1].holes.empty());
                check(first.geometry.contains({2,2}) && !first.geometry.contains({4,4}) &&
                      first.geometry.contains({12,2}));
                check(first.properties && first.properties->measurements().at("Area score")==12.5);
                check(second.kind==ObjectKind::Annotation && second.parent_id==0 &&
                      second.geometry.kind()==RoiKind::Polygon && second.geometry.polygon_parts().at(0).holes.empty() &&
                      second.geometry.contains({4,4}));
            } else {
                check(first.geometry.kind()==RoiKind::Rectangle && second.kind==ObjectKind::Detection &&
                      second.parent_id==first.id && second.geometry.kind()==RoiKind::Ellipse);
                check(second.properties && second.properties->measurements().at("Float metric")==3.25);
            }
        }
    };
    verify(*imported);
    verify(*Project::open(output));
    std::cout<<"Extended QuPath migration: exact TIFF samples, AreaROI, inert history and properties after reopen\n";
}

template<class F>
void rejects_with(F operation,std::string_view message) {
    try {operation();}
    catch(const std::invalid_argument& error) {
        if(std::string_view(error.what()).find(message)!=std::string_view::npos)return;
        throw;
    }
    throw std::runtime_error("missing QuPath refusal: "+std::string(message));
}

void si_calibration_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    struct Length {const char* unit;double half_micrometer;};
    constexpr Length lengths[]={{"nm",500},{u8"\u00b5m",0.5},{u8"\u03bcm",0.5},{"um",0.5},
                                {"mm",0.0005},{"cm",0.00005},{"m",0.0000005}};
    const auto directory=root/"si-calibration";
    fs::create_directory(directory);
    const auto fixture=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures/qupath-ome-tiff-series-0.7.0/scenes.ome.tif";
    fs::copy_file(fixture,directory/"source.ome.tif");
    const auto path=directory/"project.qpproj";
    const auto entry=[](std::size_t id,const char* unit,const Json& x,const Json& y) {
        const Json calibration={{"pixelWidth",{{"unit",unit},{"value",x}}},
                                {"pixelHeight",{{"unit",unit},{"value",y}}}};
        return Json{{"entryID",id},{"imageName",unit},{"serverBuilder",{
            {"builderType","uri"},{"providerClassName","qupath.lib.images.servers.bioformats.BioFormatsServerBuilder"},
            {"uri","file:source.ome.tif"},{"args",Json::array({"--series","0"})},
            {"metadata",{{"width",31},{"height",23},{"pixelCalibration",calibration}}}
        }}};
    };
    const auto preview=[&](const Json& images) {
        {std::ofstream file(path);file<<Json{{"version","0.7.0"},{"images",images}};check(bool(file));}
        return preview_qupath_project(path.u8string());
    };
    const auto decode_z=[](const char* unit,double value) {
        return detail::decode_qupath_axis_calibration(Json{{"zSpacing",{{"unit",unit},{"value",value}}}},Json::object());
    };
    Json images=Json::array();
    for(const auto& length:lengths) {
        images.push_back(entry(images.size()+1,length.unit,length.half_micrometer,2*length.half_micrometer));
        check(decode_z(length.unit,length.half_micrometer).z_spacing_um()==0.5);
    }
    const auto calibrated_count=images.size();
    images.push_back(entry(images.size()+1,"px",1,1));
    for(const char* unit:{u8"\u00b5m","mm"})
        for(const auto& value:{Json("NaN"),Json(nullptr)})
            images.push_back(entry(images.size()+1,unit,value,value));
    check(!decode_z("z-slice",1).z_spacing_um());
    const auto valid=preview(images);
    check(valid->issues().empty() && valid->images().size()==images.size());
    const auto output=(directory/"calibrated.qpxproj").u8string();
    const auto imported=valid->import_new(output);
    const auto reopened=Project::open(output);
    for(const auto& project:{imported,reopened})for(std::size_t i=0;i<images.size();++i) {
        const auto doc=project->document(valid->images().at(i).native_id);
        if(i<calibrated_count)check(doc->pixel_width_um()==0.5 && doc->pixel_height_um()==1.0);
        else {
            check(doc->metadata().pixel_width_um==0.375 && doc->metadata().pixel_height_um==0.625);
            check(!doc->pixel_width_um() && !doc->pixel_height_um());
        }
    }

    for(const char* unit:{u8"\u00b5m","mm"})
        rejects_with([&]{preview(Json::array({entry(1,unit,"bad",nullptr)}));},"invalid exchange calibration");
    const auto unsupported=preview(Json::array({entry(1,"in",1,1)}));
    check(unsupported->images().at(0).available && unsupported->issues().size()==2);
    for(const auto& issue:unsupported->issues())check(issue.code=="calibration_unit");
    rejects_with([&]{unsupported->import_new((directory/"unsupported.qpxproj").u8string());},"reported losses");
    rejects_with([&]{decode_z("in",1);},"unsupported saved Z spacing unit");
    for(const double value:{0.0,-1.0}) {
        rejects_with([&]{preview(Json::array({entry(1,"um",value,1)}));},"invalid exchange calibration");
        rejects_with([&]{decode_z("um",value);},"invalid saved Z spacing");
    }
    constexpr auto largest=std::numeric_limits<double>::max();
    constexpr auto smallest=std::numeric_limits<double>::denorm_min();
    rejects_with([&]{preview(Json::array({entry(1,"m",largest,1)}));},"saved pixel calibration unit conversion is not representable");
    rejects_with([&]{preview(Json::array({entry(1,"nm",smallest,1)}));},"saved pixel calibration unit conversion is not representable");
    rejects_with([&]{decode_z("m",largest);},"saved Z spacing unit conversion is not representable");
    rejects_with([&]{decode_z("nm",smallest);},"saved Z spacing unit conversion is not representable");
    rejects_with([&]{decode_z("um",std::numeric_limits<double>::infinity());},"invalid saved Z spacing");
}

void extended_builder_review_checks(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using Json=nlohmann::json;
    const auto fixtures=fs::path(QPX_PROJECT_SOURCE_ROOT)/"tests/fixtures";
    const auto source=(fixtures/"qupath-ome-tiff-series-0.7.0/scenes.ome.tif").u8string();
    Json project;
    std::ifstream(fixtures/"qupath-extended-migration-0.7.0/project/project.qpproj")>>project;
    project["images"].erase(1);
    const auto original=project.at("images").at(0).at("serverBuilder");
    const auto directory=root/"extended-builder-review";
    fs::create_directory(directory);
    const auto path=(directory/"project.qpproj").u8string();
    const auto preview=[&](const Json& builder) {
        project["images"][0]["serverBuilder"]=builder;
        {std::ofstream file(fs::u8path(path));file<<project;check(bool(file));}
        return preview_qupath_project(path,{{"1",source}});
    };
    const auto refuses=[&](const Json& builder,std::string_view code,std::string_view message) {
        const auto review=preview(builder);
        check(review->images().size()==1 && !review->images().front().available && review->issues().size()==1);
        const auto& issue=review->issues().front();
        if(issue.code!=code || issue.message.find(message)==std::string::npos)throw std::runtime_error(issue.message);
    };
    const auto pyramid=[](const Json& builder) {return Json{{"builderType","pyramidize"},{"builder",builder}};};
    auto interleaved=original.at("builder");
    const auto inner_crop=interleaved.at("builder");
    auto inner_pyramid=pyramid(pyramid(inner_crop));
    inner_pyramid["metadata"]=inner_crop.at("metadata");
    interleaved["builder"]=inner_pyramid;
    const auto valid=preview(pyramid(interleaved));
    check(valid->issues().empty() && valid->images().at(0).available);

    interleaved["builder"]["metadata"]["width"]=23;
    interleaved["builder"]["metadata"]["levels"][0]["width"]=23;
    refuses(interleaved,"unavailable_image","dimensions differ from an inner project builder");

    auto invalid=original;
    invalid["builder"]["region"]["x"]=10; // Within the TIFF, outside the immediate crop.
    refuses(invalid,"unsupported_builder","crop bounds");
    invalid=original;
    invalid["builder"]["builder"]=Json{{"builderType","rotated"},{"rotation","ROTATE_NONE"},{"builder",inner_crop}};
    refuses(invalid,"unsupported_builder","crop cannot be combined with rotation or reflection");
    invalid=original;
    invalid["metadata"]["levels"][0]["downsample"]=2;
    refuses(invalid,"unsupported_builder","level-zero canvas");
    invalid=original;
    invalid["metadata"]["levels"]=Json::array();
    refuses(invalid,"unsupported_builder","level-zero canvas");
    invalid=original;
    invalid["metadata"]["levels"][0]["width"]=15;
    refuses(invalid,"unsupported_builder","level-zero canvas");
    invalid["metadata"]["width"]=15;
    refuses(invalid,"unavailable_image","dimensions differ from the project");
    invalid=original;
    invalid["unrecognized"]=true;
    refuses(invalid,"unsupported_builder","unsupported pyramidize builder field: unrecognized");
    invalid=original;
    invalid["builder"]["builderType"]="color_deconvolved";
    refuses(invalid,"unsupported_builder","unsupported image server builder: color_deconvolved");

    invalid=pyramid(original.at("builder").at("builder").at("builder"));
    invalid["builder"]["providerClassName"]="qupath.lib.images.servers.openslide.OpenslideServerBuilder";
    invalid["builder"]["args"]=Json::array();
    refuses(invalid,"unsupported_builder","pyramidize wrapper is not supported over OpenSlide bounds views");
    invalid=original;
    for(int i=0;i<32;++i)invalid=pyramid(invalid);
    refuses(invalid,"unsupported_builder","nesting exceeds 32 wrappers");
}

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
        if(has_ome_zarr())ngff_project_checks(root);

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
            ome_tiff_series_project_checks(root);
            const auto crop_root=root/"crop";
            std::filesystem::create_directory(crop_root);
            ome_tiff_series_project_checks(crop_root,true);
            cropped_tiff_review_checks(root);
            tile_project_checks(root);
            line_project_checks(root);
            workflow_project_checks(root);
            transformed_project_checks(root);
            transformed_project_checks(root,true);
            nested_tiff_project_checks(root);
            extended_migration_checks(root);
            si_calibration_checks(root);
            extended_builder_review_checks(root);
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
