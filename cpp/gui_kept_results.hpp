#pragma once

#include "gui_analysis_origin.hpp"
#include "gui_bottom_panel.hpp"
#include "gui_project_preferences.hpp"
#include "gui_record_list.hpp"
#include "qupathxx/project.hpp"

#include <rmlui_visual/collection.hpp>
#include <rmlui_visual/extensions.hpp>
#include <sstream>

namespace qpx::detail {

struct KeptResultPreference {
    std::string path,project;
    std::uint64_t generation=0,image=0,record=0;

    static std::optional<KeptResultPreference> parse(const std::string& value) {
        if(value.empty() || value.size()>65664)return {};
        std::istringstream tokens(value);
        KeptResultPreference result;
        std::string encoded,token;
        if(!(tokens>>encoded>>result.project) || result.project.size()!=32 ||
            result.project.find_first_not_of("0123456789abcdef")!=std::string::npos)return {};
        result.path=ui::ProjectPreferences::decode(encoded);
        if(result.path.empty())return {};
        for(auto* number:{&result.generation,&result.image,&result.record}) {
            if(!(tokens>>token))return {};
            const auto end=token.data()+token.size();
            const auto parsed=std::from_chars(token.data(),end,*number);
            if(parsed.ec!=std::errc{} || parsed.ptr!=end || !*number)return {};
        }
        if(tokens>>token)return {};
        return result;
    }

    static std::string capture(const Project& project,const AnalysisJobOrigin& origin) {
        if(project.path().empty() || !project.generation() || !origin.image || !origin.kept ||
            !project.recovery_source().empty())return {};
        return ui::ProjectPreferences::encode(project.path())+" "+project.identity()+" "+
            std::to_string(project.generation())+" "+std::to_string(origin.image)+" "+std::to_string(origin.kept);
    }

    bool matches(const Project& candidate) const {
        return path==candidate.path() && project==candidate.identity() && generation==candidate.generation() &&
            candidate.recovery_source().empty();
    }
};

class KeptAnalysisRuns {
    using Task=ui::WorkflowTask;
    struct Run {
        Task task;
        std::uint64_t annotation;
        const char* family;
    };
    std::map<std::uint64_t,Run,std::greater<>> runs_;
    ui::RecordRows rows_;
    std::weak_ptr<const char> owner_;
    std::shared_ptr<const rmlui_visual::CollectionSnapshot> collection_;
    std::uint64_t workspace_=0,scope_=0;

public:
    void refresh(const Document& document,std::uint64_t workspace) {
        const auto owner=tool_document_identity(document);
        if(workspace_!=workspace || owner_.owner_before(owner) || owner.owner_before(owner_)) {
            owner_=owner;
            rows_=ui::RecordRows{};
            workspace_=workspace;
            ++scope_;
        }
        rows_.refresh(&document,document.revision(),workspace,[&](auto& rows) {
            collection_.reset();
            runs_.clear();
            for(const auto& record:document.analysis_records())
                runs_.emplace(record.id,Run{Task::Region,record.result.object_id,"ROI channel means"});
            for(const auto& record:document.tissue_records())
                runs_.emplace(record->id,Run{Task::Tissue,record->result->object_id(),"Tissue components"});
            for(const auto& record:document.cell_records())
                runs_.emplace(record->id,Run{Task::Cells,record->result->nuclei()->object_id(),"Cells"});
            rows.reserve(runs_.size());
            for(const auto& [id,run]:runs_) {
                const auto object=document.objects().find(run.annotation);
                const auto* name=object!=document.objects().end() && !object->second.name.empty()?
                    object->second.name.c_str():ui::i18n::text("Annotation");
                const auto label=std::string(ui::i18n::text(run.family))+"  /  "+name+" (#"+std::to_string(run.annotation)+")";
                rows.push_back(ui::record_row(id,label,run.family));
            }
        });
    }

    std::uint64_t draw(const Document& document,std::uint64_t selected) const {
        ui::RecordListActions actions;
        actions.status=[&](std::uint64_t id){return analysis_kept_status(document,runs_.at(id).task,id).value_or("");};
        return ui::draw_record_list("Kept results",rows_,selected,actions,false,nullptr,
            ui::RecordListHeading::Hide,ImGui::GetContentRegionAvail().y);
    }

    static std::uint64_t row_id(std::string_view row) {
        if(row.empty())return 0;
        std::uint64_t id=0;
        const auto end=row.data()+row.size();
        const auto parsed=std::from_chars(row.data(),end,id);
        return parsed.ec==std::errc{} && parsed.ptr==end?id:0;
    }

    std::uint64_t latest() const {return runs_.empty()?0:runs_.begin()->first;}

    const std::shared_ptr<const rmlui_visual::CollectionSnapshot>& collection(std::string_view view) {
        if(!collection_ || collection_->id!=view) {
            auto snapshot=std::make_shared<rmlui_visual::CollectionSnapshot>();
            snapshot->id=view;
            snapshot->label=ui::i18n::text("Kept results");
            snapshot->state=rows_.rows.empty()?rmlui_visual::CollectionState::Empty:rmlui_visual::CollectionState::Ready;
            snapshot->scope=std::to_string(scope_);
            if(rows_.rows.empty())snapshot->message=ui::i18n::text("No kept records");
            snapshot->rows.reserve(rows_.rows.size());
            for(const auto& row:rows_.rows) {
                const auto suffix_length=row.identifier.size()+2;
                snapshot->rows.push_back({row.identifier,"#"+row.identifier+"  "+
                    row.label.substr(0,row.label.size()-suffix_length),{}});
            }
            collection_=std::move(snapshot);
        }
        return collection_;
    }

    AnalysisJobOrigin origin(const Document& document,AnalysisOriginContext context,std::uint64_t record) const {
        const auto& run=runs_.at(record);
        return analysis_job_origin(run.task,document,run.annotation,context,record);
    }
    std::optional<AnalysisJobOrigin> restore(const Document& document,AnalysisOriginContext context,std::uint64_t record) {
        refresh(document,context.workspace);
        if(runs_.find(record)==runs_.end())return {};
        return origin(document,context,record);
    }
};

class ArchivedResultExtension {
    struct Frame {
        const Document* document;
        KeptAnalysisRuns& results;
        std::uint64_t workspace;
        std::function<AnalysisOriginContext()> context;
        std::function<void(AnalysisJobOrigin)> reveal;
    };
    const Frame* frame_=nullptr;

public:
    class Scope {
        ArchivedResultExtension& extension_;
        Frame frame_;
    public:
        Scope(ArchivedResultExtension& extension,const Document* document,KeptAnalysisRuns& results,std::uint64_t workspace,
                std::function<AnalysisOriginContext()> context,std::function<void(AnalysisJobOrigin)> reveal)
            :extension_(extension),frame_{document,results,workspace,std::move(context),std::move(reveal)} {extension_.frame_=&frame_;}
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
        ~Scope(){extension_.frame_=nullptr;}
    };

    void register_capabilities(rmlui_visual::Extensions& extensions) {
        using namespace rmlui_visual;
        extensions.register_provider("qupathxx.archived-results",[this] {
            return LiveCollection{[this]() -> std::shared_ptr<const CollectionSnapshot> {
                if(!frame_ || !frame_->document)return {};
                frame_->results.refresh(*frame_->document,frame_->workspace);
                return frame_->results.collection(ui::BottomPanel::results);
            },{{"inspect",ui::i18n::text("Open kept result"),[this](const ActionContext& item) {
                if(!frame_ || !frame_->document)return;
                if(auto origin=frame_->results.restore(*frame_->document,frame_->context(),KeptAnalysisRuns::row_id(item.item)))
                    frame_->reveal(std::move(*origin));
            },{}}},[this] {
                if(!frame_ || !frame_->document)return std::string{};
                const auto image=frame_->context().image;
                return image?std::to_string(image):std::string("standalone");
            }};
        });
        extensions.register_action("qupathxx.archived-results.latest",[this](const ActionContext&) {
            if(auto origin=frame_->results.restore(*frame_->document,frame_->context(),frame_->results.latest()))
                frame_->reveal(std::move(*origin));
        },[this](const ActionContext&) {
            if(!frame_ || !frame_->document)return ActionStatus{true,false,false,"Open an image first."};
            frame_->results.refresh(*frame_->document,frame_->workspace);
            const auto available=frame_->results.latest()!=0;
            return ActionStatus{true,available,false,available?"":"No kept records"};
        });
    }
};

}
