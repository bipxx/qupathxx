#pragma once
#include "gui_components.hpp"
#include "gui_layout.hpp"
#include "qupathxx/project.hpp"

namespace qpx::ui {
// Presentation over an owned ProjectImage snapshot. Editing stays with Project
// and EntryEditor; inspecting an entry never activates it or reads slide pixels.
inline void ImageMetadata(const ProjectImage& image) {
    std::size_t index=0;
    const auto row=[&](const std::string& key,const std::string& value,bool copyable=false) {
        const auto id="meta-"+std::to_string(index++);
        PropertyRow(id.c_str(),key.empty()?"\xe2\x80\x94":key,value.empty()?"\xe2\x80\x94":value,copyable,true);
    };
    for(const auto& [key,value]:image.metadata)row(key,value);
    row(i18n::text("Source"),image.embedded?i18n::text("Embedded RGB"):image.source_path,
        !image.embedded && !image.source_path.empty());
    if(!image.embedded && !image.reader.empty())row(i18n::text("Reader"),image.reader);
    if(image.description && !image.description->empty()) {
        ImGui::Spacing();TextDisabled("Entry description");ImGui::PushTextWrapPos(0);ui::DataText(image.description->c_str());ImGui::PopTextWrapPos();
    }
    if(!image.tags.empty()) {
        ImGui::Spacing();TextDisabled("Entry tags");
        for(std::size_t i=0;i<image.tags.size();++i) {
            if(i>0)ImGui::SameLine();
            Badge(image.tags[i],Tone::Neutral);
        }
    }
}
}
