#include "format_family_catalog.hpp"
#include "matrix_format_registry.hpp"
#include "annotation_format_registry.hpp"
#include "format_plugin_loader.hpp"
#include <nlohmann/json.hpp>

namespace qpx::detail {
std::string format_family_catalog_json() {
    using Json=nlohmann::json;
    Json matrices=Json::array(),annotations=Json::array(),labels=Json::array(),images=Json::array();
    for(const auto& value:matrix_format_catalog()) {
        Json row{{"provider_id",value.provider_id},{"display_name",value.display_name},
            {"available",value.available},{"unavailable_reason",value.unavailable_reason},
            {"can_open",value.can_open},{"can_import",value.can_import}};
        if(value.format==MatrixFormat::MatrixMarket) {
            row["can_import_gzip"]=value.can_import_gzip;
            row["can_import_zip"]=value.available;
            row["can_import_zip_deflate"]=value.can_import_gzip;
            row["can_import_real"]=value.available;
        }
        matrices.push_back(std::move(row));
    }
    for(const auto& value:annotation_format_catalog())
        annotations.push_back({{"provider_id",value.provider_id},{"display_name",value.display_name},
            {"available",value.available},{"unavailable_reason",value.unavailable_reason},
            {"import_text",value.import_text},{"import_file",value.import_file},
            {"export_text",value.export_text},{"export_file",value.export_file},
            {"clipboard",value.clipboard},{"class_context",value.class_context}});
    for(const auto& provider:format_plugin_catalog().providers) {
        const auto& value=provider->info;
        Json row{{"provider_id",value.provider_id},{"display_name",value.display_name},
            {"available",true},{"unavailable_reason",""},{"format_id",value.format_id},
            {"version",value.version},{"contract",value.contract},{"implementation_sha256",value.implementation_sha256}};
        if(value.domain==FormatPluginDomain::Matrix || value.domain==FormatPluginDomain::MatrixWriter) {
            const bool writer=value.domain==FormatPluginDomain::MatrixWriter;
            row["available"]=has_expression_matrix_storage();
            row["unavailable_reason"]=has_expression_matrix_storage()?"":"Native project/SQLite storage is disabled";
            row["can_open"]=false;row["can_import"]=!writer;
            if(writer)row["can_export"]=has_expression_matrix_storage();
            matrices.push_back(std::move(row));
        } else if(value.domain==FormatPluginDomain::LabelWriter) {
            row["export_file"]=true;labels.push_back(std::move(row));
        } else if(value.domain==FormatPluginDomain::ImageWriter) {
            const bool directory=image_writer_directory_abi(value.abi);
            row["export_file"]=!directory;
            row["export_directory"]=directory;
            row["export_stack"]=image_writer_stack_abi(value.abi);
            row["export_explicit_time"]=image_writer_explicit_time_abi(value.abi);
            row["export_pyramid"]=image_writer_pyramid_abi(value.abi);
            if(provider->image_file_plane_times || provider->image_directory_plane_times)row["export_plane_times"]=true;
            if(provider->image_directory_scaled_pyramid)row["export_fractional_pyramid_scales"]=true;
            if(value.abi==QPX_IMAGE_WRITER_ABI_V9)row["export_icc_profile"]=true;
            if(value.abi==QPX_IMAGE_WRITER_ABI_V10)row["export_preview"]=true;
            images.push_back(std::move(row));
        } else {
            const bool writer=value.domain==FormatPluginDomain::AnnotationWriter;
            row["import_text"]=false;row["import_file"]=!writer;row["export_text"]=false;row["export_file"]=writer;
            row["clipboard"]=false;row["class_context"]=!writer;annotations.push_back(std::move(row));
        }
    }
    Json result{{"schema","qpx.format-catalog/1"},{"matrix",std::move(matrices)},
        {"annotations",std::move(annotations)}};
    if(!labels.empty())result["labels"]=std::move(labels);
    if(!images.empty())result["image_writers"]=std::move(images);
    const auto diagnostics=format_plugin_diagnostics();if(!diagnostics.empty())result["plugin_diagnostics"]=diagnostics;
    return result.dump()+"\n";
}
}
