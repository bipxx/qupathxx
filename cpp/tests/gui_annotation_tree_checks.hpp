#pragma once

#include "../gui_annotation_tree.hpp"
#include "../gui_draft.hpp"

namespace annotation_tree_checks {
using namespace qpx;

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    auto doc=std::make_shared<Document>(Image(1024,768,std::vector<std::uint8_t>(1024*768*3,125)));
    const auto north=doc->add_rectangle({180,160,240,220},"Region North");
    const auto south=doc->add_rectangle({540,180,240,220},"Region South");
    const auto first=doc->add_rectangle({210,190,90,80},"Duplicate marker");
    const auto second=doc->add_rectangle({590,230,100,82},"Duplicate marker");
    doc->reparent_annotation(first,north);
    doc->reparent_annotation(second,south);
    doc->set_class("MarkerA",0xce774a);
    doc->set_class("MarkerB",0x5797ed);
    doc->classify_annotation(first,"MarkerA");
    doc->classify_annotation(second,"MarkerB");
    auto project=std::make_shared<Project>();
    const auto image=project->add_document(doc,"Hierarchy fixture");
    project->set_view(image,{{512,384},1.5,{}});
    const auto path=directory/"annotation-tree.qpxproj";
    project->save_new(path.u8string());
    const auto saved=read(path);
    const auto generation=project->generation(),revision=doc->revision();

    const auto control=[](std::uint64_t id) {
        constexpr auto mount=ui::annotation_tree_mount;
        return rmlui_visual::collection_control_id(mount,std::to_string(id),mount);
    };
    const auto disclosure=rmlui_visual::collection_disclosure_id(ui::annotation_tree_mount,
        std::to_string(south),ui::annotation_tree_mount);
    GuiOptions options;
    options.width=1440;
    options.height=1100;
    options.ui_scale=2;
    options.docked_workspace=true;
    options.settle_tiles=true;
    options.autosave_interval_seconds=0;
    const auto layout=directory/"tree.ini";
    options.layout_path=layout.u8string();
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx sidebar=annotations\n");

    workbench_action_checks::TraceScope observed;
    detail::DraftEditorTrace editor;
    struct Restore {
        detail::DraftEditorTrace* editor=detail::draft_editor_trace;
        bool names=std::exchange(ui::i18n::observe_surface_names,true);
        ~Restore(){detail::draft_editor_trace=editor;ui::i18n::observe_surface_names=names;}
    } restore;
    detail::draft_editor_trace=&editor;
    std::vector<std::uint64_t> selected;
    std::uint64_t primary=0;
    editor.after_editor=[&](auto&,auto&,ObjectSelection& selection,const char*,bool,bool) {
        selected=selection.ids();
        primary=selection.primary();
    };
    const auto find=[&](std::string_view id,bool by_caption=false) -> const ui::LayoutItem* {
        const auto& items=observed.layout.items;
        const auto at=std::find_if(items.begin(),items.end(),[&](const auto& item){
            return item.surface=="pane/Annotations" && (by_caption?item.caption==id:item.command==id);
        });
        return at==items.end()?nullptr:&*at;
    };
    struct Click {int frame; std::string id; bool caption=false,shift=false,ctrl=false;};
    const std::array clicks={Click{5,control(north)},Click{12,control(first),false,true},
        Click{19,control(second),false,false,true},Click{27,disclosure},
        Click{36,"##Object filter",true},Click{65,"Clear",true},Click{74,disclosure}};
    int frame=0;
    ImVec2 pointer;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(frame==0) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        for(const auto& click:clicks) {
            const int step=frame-click.frame;
            if(step<0 || step>3)continue;
            if(step==0) {
                const auto* row=find(click.id,click.caption);
                check(row!=nullptr,"Missing Annotation control "+click.id+" at frame "+std::to_string(frame));
                if(click.id=="Clear") {
                    const auto* field=find("##Object filter",true);
                    check(field && !field->rect.Overlaps(row->rect),"Clear overlaps the native filter input");
                }
                pointer=row->rect.GetCenter();
                if(click.shift)io.AddKeyEvent(ImGuiMod_Shift,true);
                if(click.ctrl)io.AddKeyEvent(ImGuiMod_Ctrl,true);
            }
            io.AddMousePosEvent(pointer.x,pointer.y);
            if(step==1 || step==2)io.AddMouseButtonEvent(0,step==1);
            if(step==3) {
                if(click.shift)io.AddKeyEvent(ImGuiMod_Shift,false);
                if(click.ctrl)io.AddKeyEvent(ImGuiMod_Ctrl,false);
            }
        }
        const auto key=[&](int at,ImGuiKey key) {
            if(frame==at || frame==at+1)io.AddKeyEvent(key,frame==at);
        };
        if(frame==42)io.AddInputCharactersUTF8("DUPLICATE markerB");
        key(49,ImGuiKey_Enter);
        key(54,ImGuiKey_RightArrow);
        key(59,ImGuiKey_Enter);
        key(81,ImGuiKey_RightArrow);
        key(85,ImGuiKey_LeftArrow);
        key(89,ImGuiKey_LeftArrow);
        if(frame==96 || frame==97)
            workbench_action_checks::physical(ImGuiMod_Ctrl|ImGuiKey_F6,frame==96);
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==4) {
            const auto* row_north=find(control(north));
            const auto* row_south=find(control(south));
            const auto* row_first=find(control(first));
            const auto* row_second=find(control(second));
            check(row_north && row_south && row_first && row_second && row_north->rect.Min.y<row_first->rect.Min.y &&
                row_first->rect.Min.y<row_south->rect.Min.y && row_south->rect.Min.y<row_second->rect.Min.y,
                "The annotation tree did not show the exact parent-first order");
        }
        if(frame==16)check(selected==std::vector<std::uint64_t>{north,first} && primary==first,
            "Shift selected by numeric ID instead of displayed hierarchy order");
        if(frame==23)check(selected==std::vector<std::uint64_t>{north,first,second} && primary==second,
            "Ctrl selection did not reach the second duplicate annotation ID");
        if(frame==32)check(!find(control(second)) && primary==second,"Disclosure changed native selection");
        if(frame==46)check(find(control(south)) && find(control(second)) && !find(control(north)) && !find(control(first)) &&
            selected==std::vector<std::uint64_t>{north,first,second} && primary==second,
            "Filtering lost the ancestor, selected IDs or case-insensitive match");
        if(frame==63)check(selected==std::vector<std::uint64_t>{second} && primary==second,
            "Enter from the filtered tree failed to select the exact child");
        if(frame==71)check(!find(control(second)) && find(control(first)) && primary==second,
            "Clear failed to restore branch state and native selection");
        if(frame==79)check(find(control(second)) && primary==second,
            "Expanding the branch did not restore the selected child");
        if(frame==94)check(!find(control(second)) && primary==second,"Keyboard collapse changed the selected child");
        if(frame==100)check(observed.commands.retained_focus==ui::CommandId::Shell_Select && primary==second,
            "Focus Next Region from the primary Annotations tree did not reach the slide toolbar");
    };
    const auto report=run_project_gui(project,103,{},options);
    check(report.canvas_visible && report.tiles_settled && report.selected_ids==std::vector<std::uint64_t>{second} &&
        report.primary_selection==second && report.active_image==image &&
        std::abs(report.final_center.x-512)<1e-8 && std::abs(report.final_center.y-384)<1e-8 &&
        report.final_zoom==1.5,"Tree navigation altered the native selection, source image or camera");
    check(read(path)==saved && project->generation()==generation && doc->revision()==revision &&
        doc->annotation(first).parent_id==north && doc->annotation(second).parent_id==south,
        "Tree navigation wrote project, object or hierarchy data");
    std::cout<<"Docked Annotations at 200% passed parent-first order, exact duplicate IDs, Ctrl/Shift selection, ancestor filtering, collapse restore, keyboard traversal, next region, and project/camera identity\n";
}

}
