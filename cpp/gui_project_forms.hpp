#pragma once
#include "gui_path_field.hpp"
#include "gui_actions.hpp"
#include "gui_quick_pick.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/qupath_project.hpp"
#include "ascii_case.hpp"
#include <deque>

namespace qpx::detail {
enum class ProjectForm {None,Open,Save,Add,Relink};
struct ProjectFormRequests {bool open=false,refresh_review=false,add=false;std::uint64_t relink=0;};
struct GuiPathDrop {std::vector<std::string> paths;double x=0,y=0;};
struct ProjectReaderChoice {std::string id,title;};
struct ProjectReaderAccess {ui::GuiAccessibility& accessibility;std::uint64_t workspace;bool blocked;};
// Presentation and requests only. Native project/reader jobs remain with run_gui.
class GuiProjectForms {
    std::deque<std::string> queue_;
    std::size_t completed_=0,total_=0;
    std::vector<std::pair<std::string,std::string>> failures_;
    ui::GuiQuickPick reader_picker_{"##Image reader picker"};
    std::uint64_t reader_form_revision_=0;
    std::pair<std::uint64_t,std::uint64_t> reader_owner_{};
    static void submit(const rmlui_visual::ActionRegistry& actions,ui::CommandId command,
            const char* caption,ui::Icon icon,bool entered=false,const char* shortcut=nullptr) {
        const auto id=ui::action_id(command);
        const auto status=actions.status(id);
        if(ui::IconButton(caption,icon,ui::action_availability(status),shortcut) || entered)actions.invoke(id);
        ui::trace_layout_command(id.data());
    }
    void heading(const char* caption) {
        ui::ActionRow row(1);
        {ui::design::Heading heading;ImGui::AlignTextToFramePadding();ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+row.field_width());ui::TextUnformatted(caption);ImGui::PopTextWrapPos();}
        row.next();if(ui::IconButton("Close",ui::Icon::Close)){select(ProjectForm::None);focus_open=focus_save=focus_image=false;}
    }
public:
    ProjectForm shown=ProjectForm::None;
    bool focus_open=false,focus_save=false,focus_image=false;
    ui::PathField destination{{"##Project path",ui::PathRole::NewFile,{".qpxproj"},"","Destination .qpxproj file",true}};
    ui::PathField open_path{{"##Open project path",ui::PathRole::OpenFile,{".qpxproj",".qpproj"},"","Project file to open",true}};
    ui::PathField image{{"##Image source",ui::PathRole::OpenFile,{},"","Image file to add or relink",true}};
    ui::PathField qupath_destination{{"##QuPath destination",ui::PathRole::NewFile,{".qpxproj"},"","New native project destination"}};
    std::string saved_destination;
    explicit GuiProjectForms(const GuiOptions& options) {
        open_path.set_option(options.project_open_path);image.set_option(options.project_image_path);
        if(options.project){saved_destination=options.project->path();destination.set(saved_destination);}
        shown=!options.project_open_path.empty()?ProjectForm::Open:!options.project_image_path.empty()?ProjectForm::Add:ProjectForm::None;
    }
    void select(ProjectForm next) {
        if(shown==ProjectForm::Save && next!=ProjectForm::Save)destination.set(saved_destination);
        if(shown!=next)++reader_form_revision_;
        shown=next;
    }
    std::vector<ui::PathField*> paths(){return {&destination,&open_path,&image,&qupath_destination};}
    void draw_save(const ui::PathContext& context,const rmlui_visual::ActionRegistry& actions,bool busy,
            const std::function<void()>& mark) {
        if(shown!=ProjectForm::Save)return;
        heading("Save project as...");
        if(focus_save){destination.request_focus();focus_save=false;}
        destination.draw(context,busy,{},[&](bool entered) {
            submit(actions,ui::CommandId::Project_SubmitSaveAs,"Save project",ui::Icon::Save,entered,
                ui::command_chord(ui::CommandId::Header_SaveProject));
            mark();
        },"File");
    }
    void draw_open(const ui::PathContext& context,const rmlui_visual::ActionRegistry& actions,bool busy,bool reviewing,
            const std::shared_ptr<const QuPathProjectPreview>& preview,bool& losses) {
        if(shown!=ProjectForm::Open)return;
        heading("Open project...");
        if(focus_open){open_path.request_focus();focus_open=false;}
        auto extension=std::filesystem::u8path(open_path.text()).extension().u8string();ascii_lower_in_place(extension);const bool qupath=extension==".qpproj";
        const char* label=qupath?(preview?"Import reviewed project (Ctrl+O)":"Review QuPath project (Ctrl+O)"):"Open project (Ctrl+O)";
        open_path.draw(context,busy,{},[&](bool entered) {
            submit(actions,ui::CommandId::Project_SubmitOpen,label,qupath?ui::Icon::Import:ui::Icon::Open,entered);
        },"File");
        if(reviewing)ui::TextDisabled("Reviewing QuPath project...");
        if(qupath && preview) {
            ui::Text("Reviewed %zu images",preview->images().size());
            ImGui::BeginChild("QuPath import report",ImVec2(0,180),true,ImGuiWindowFlags_HorizontalScrollbar);
            ImGuiListClipper rows;const auto count=preview->images().size();rows.Begin(int(count+preview->issues().size()));
            while(rows.Step())for(int row=rows.DisplayStart;row<rows.DisplayEnd;++row) {
                if(std::size_t(row)<count){const auto& item=preview->images()[row];ui::Text("%s: %s, %zu objects",item.name.c_str(),item.available?"available":"unavailable",item.objects);}
                else {const auto& issue=preview->issues()[row-count];ui::Text("%s (%zu)",issue.message.c_str(),issue.count);}
            }ImGui::EndChild();
            if(!preview->issues().empty())ui::Checkbox("Accept reported project import losses",&losses);
            qupath_destination.draw(context,busy,{},[&](bool) {
                submit(actions,ui::CommandId::Project_RefreshReview,"Refresh QuPath review",ui::Icon::Refresh);
            },"Export destination");
            ui::TextDisabled("Existing destination files are preserved.");
        }
    }
    void draw_image(const ui::PathContext& context,const rmlui_visual::ActionRegistry& actions,bool busy,
            const std::vector<ProjectImage>& images,int& reader,const std::vector<ProjectReaderChoice>& readers,
            const ProjectReaderAccess* access=nullptr) {
        if(shown!=ProjectForm::Add && shown!=ProjectForm::Relink)return;
        const bool relinking=shown==ProjectForm::Relink;heading(relinking?"Relink image":"Add images");
        if(shown==ProjectForm::None)return;
        if(focus_image){image.request_focus();focus_image=false;}
        for(const auto& entry:images)if(*image.text() && entry.source_path==image.state().resolved){ui::TextWrapped("This file is already in the project as %s.",entry.name.c_str());break;}
        image.draw(context,busy,{},[&](bool entered) {
            submit(actions,relinking?ui::CommandId::Project_SubmitRelink:ui::CommandId::Project_SubmitAdd,
                relinking?ui::presentation_label(ui::CommandId::Key_RelinkImage,"Relink image (F9)"):"Add image###Add image (F8)",
                relinking?ui::Icon::Link:ui::Icon::Plus,entered,
                ui::command_chord(relinking?ui::CommandId::Key_RelinkImage:ui::CommandId::Header_AddImages));
        },"File");
        if(!relinking) {
            ui::SetNextItemWidth(-1);
            if(!access) {
                std::string labels;
                for(const auto& choice:readers) {labels+=choice.title;labels+='\0';}
                ui::Combo("Reader",&reader,labels.c_str());
            } else {
                const auto* value=ui::i18n::text(readers.at(reader).title.c_str());
                const auto caption=ui::data_label(value,"image-reader");
                auto& accessibility=access->accessibility;
                const bool enabled=!access->blocked && !busy;
                ImGui::BeginDisabled(!enabled);
                ui::field("Reader",[&](const char*) {
                    bool pressed=ui::Button(caption.c_str(),{ImGui::CalcItemWidth(),0});
                    if(accessibility) {
                        const auto id="host/project/reader/"+std::to_string(access->workspace)+"/"+std::to_string(reader_form_revision_);
                        const auto name=std::string(ui::i18n::text("Reader"))+" ("+value+")";
                        const auto* node=accessibility.item(id,{},name,ui::GuiAccessibility::Role::Button,enabled);
                        if(node && node->enabled && accessibility.take(id,ui::GuiAccessibility::Action::Invoke)) {
                            accessibility.focus_item();
                            pressed=true;
                        }
                    }
                    if(pressed) {
                        reader_owner_={access->workspace,reader_form_revision_};
                        reader_picker_.request();
                    }
                    return pressed;
                });
                ImGui::EndDisabled();
            }
        }
        draw_progress();
    }
    void draw_reader_picker(ui::RmlShell& shell,std::uint64_t workspace,bool blocked,
            const std::vector<ProjectReaderChoice>& readers,int& reader) {
        if(!reader_picker_.active())return;
        blocked|=shown!=ProjectForm::Add || reader_owner_!=std::make_pair(workspace,reader_form_revision_);
        std::vector<rmlui_visual::CommandContribution> choices;
        choices.reserve(readers.size());
        for(std::size_t i=0;i<readers.size();++i) {
            const auto& choice=readers[i];
            choices.push_back({choice.id,ui::i18n::text(choice.title.c_str()),{},{},true,choice.id,{},{},i==std::size_t(reader)?0u:1u});
        }
        if(const auto selected=reader_picker_.draw(shell,choices,blocked,"Find image readers","No matching readers",{},true)) {
            const auto found=std::find_if(readers.begin(),readers.end(),[&](const auto& choice){return choice.id==*selected;});
            if(found!=readers.end())reader=static_cast<int>(found-readers.begin());
        }
    }
    void enqueue(const std::vector<std::string>& paths) {
        if(queue_.empty()){completed_=total_=0;failures_.clear();}
        for(const auto& path:paths){queue_.push_back(path);++total_;}
        if(shown!=ProjectForm::Add)++reader_form_revision_;
        shown=ProjectForm::Add;
    }
    bool adding() const{return !queue_.empty();}
    std::size_t completed() const{return completed_;}
    std::size_t total() const{return total_;}
    const std::vector<std::pair<std::string,std::string>>& failures() const{return failures_;}
    void finish_one(const std::string& error={}) {
        if(queue_.empty())return;
        if(!error.empty())failures_.emplace_back(std::filesystem::u8path(queue_.front()).filename().u8string(),error);
        queue_.pop_front();++completed_;
    }
    void process_one(const std::function<bool(const std::string&)>& add) {
        if(queue_.empty())return;
        try{if(add(queue_.front()))finish_one();}catch(const std::exception& e){finish_one(e.what());}
    }
    void draw_progress() const {
        if(adding())ui::TextWrapped("Adding %zu of %zu",completed_+1,total_);
        for(const auto& failure:failures_)ui::TextWrapped("%s: %s",failure.first.c_str(),ui::i18n::text(failure.second.c_str()));
    }
};
// Position is captured by GLFW, never inferred from ImGui hover during OS drag.
inline bool route_path_drop(const GuiPathDrop& drop,GuiProjectForms& forms,const std::vector<ui::PathField*>& fields,bool blocked,ImGuiID modal=0,bool has_project=true,std::string* blocked_error=nullptr,const char** refusal_key=nullptr) {
    const auto refused=[&](const char* key){if(blocked_error)*blocked_error=ui::i18n::text(key);if(refusal_key)*refusal_key=key;};
    if(drop.paths.empty())return false;
    if(blocked && !modal){refused("Wait for the current work to finish.");return false;}
    for(auto* field:fields)if(field->hit(drop.x,drop.y,modal)){field->drop(drop.paths.front(),drop.paths.size()>1);return true;}
    if(blocked || modal){refused("Finish the current dialog first.");return false;}
    if(!has_project){refused("Open a project to add images.");return true;}
    auto extension=std::filesystem::u8path(drop.paths.front()).extension().u8string();ascii_lower_in_place(extension);
    if(drop.paths.size()==1 && (extension==".qpxproj" || extension==".qpproj")){forms.open_path.drop(drop.paths.front());forms.select(ProjectForm::Open);}
    else forms.enqueue(drop.paths);
    return true;
}
struct GuiProjectFormsTrace {
    std::function<void(GuiProjectForms&,const std::vector<ui::PathField*>&,std::vector<GuiPathDrop>&)> before_frame;
};
inline thread_local GuiProjectFormsTrace* project_forms_trace=nullptr;
}
