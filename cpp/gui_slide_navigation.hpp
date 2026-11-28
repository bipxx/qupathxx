#pragma once

#include "gui_quick_pick.hpp"
#include "gui_slide_session.hpp"

namespace qpx::ui {

class GuiSlideNavigation {
    using Id=SlideSession::Id;
    using HeaderAction=rmlui_visual::ViewHeaderAction;
    struct Choice {
        Id image;
        std::string id,title,detail,keywords;
        std::size_t priority;
        bool available;
    };
    GuiQuickPick picker_{"##Slide navigation"};
    GuiQuickPick tab_menu_{"##Slide tab actions"};
    struct MenuTarget { std::uint64_t scope; std::size_t group; Id image; };
    std::optional<MenuTarget> menu_target_;
    std::vector<Choice> choices_;
    std::uint64_t picker_scope_=0;
    bool multiple_=false;

    static std::string id(std::uint64_t scope,Id image) {
        return "slide/"+std::to_string(scope)+"/"+std::to_string(image);
    }
    static std::string title(const ProjectImage& image) {
        return image.name+" (#"+std::to_string(image.id)+")";
    }
public:
    enum class Selection { Single, Multiple };
    static std::string mount(std::size_t group) {
        return group==0?std::string(slide_tab_mount):group==1?std::string(other_slide_tab_mount):
            "slide-tabs-"+std::to_string(group);
    }
    static std::string tab_command(std::uint64_t scope,Id image) {
        return rmlui_visual::view_header_id(HeaderAction::View,id(scope,image));
    }
    static std::string tab_control(std::uint64_t scope,Id image,std::size_t group=0) {
        return rmlui_visual::view_mount_control_id(mount(group),tab_command(scope,image));
    }
    static std::string close_command(std::uint64_t scope,Id image) {
        return rmlui_visual::view_header_id(HeaderAction::EditorClose,id(scope,image));
    }
    static std::string more_command() {
        return rmlui_visual::view_header_id(HeaderAction::Overflow,{});
    }
    static const ProjectImage* find(const std::vector<ProjectImage>& catalogue,Id image) {
        const auto it=std::lower_bound(catalogue.begin(),catalogue.end(),image,
            [](const auto& row,Id value){return row.id<value;});
        return it!=catalogue.end() && it->id==image?&*it:nullptr;
    }
    bool active() const {return picker_.active();}
    void request(std::uint64_t scope,const std::vector<ProjectImage>& catalogue,const SlideSession& session,
            std::optional<std::size_t> group={},Selection selection=Selection::Single) {
        if(active())return;
        choices_.clear();
        for(const auto& image:catalogue) {
            if(group && session.editors().location(image.id)!=group)continue;
            std::string keywords;
            for(const auto& [key,value]:image.metadata)keywords+=" "+key+" "+value;
            for(const auto& tag:image.tags)keywords+=" "+tag;
            choices_.push_back({image.id,id(scope,image.id),title(image),
                image.embedded?i18n::text("Embedded RGB"):image.source_path,
                std::move(keywords),session.priority(image.id),image.available});
        }
        picker_scope_=scope;
        multiple_=selection==Selection::Multiple;
        picker_.request();
    }
    std::vector<Id> draw_picker(RmlShell& shell,std::uint64_t scope,bool blocked,
            const std::vector<ProjectImage>& catalogue) {
        if(!active())return {};
        std::vector<rmlui_visual::CommandContribution> rows;
        rows.reserve(choices_.size());
        for(const auto& choice:choices_) {
            const auto* current=find(catalogue,choice.image);
            const bool available=choice.available && current && current->available;
            rows.push_back({choice.id,choice.title,{},{},available,choice.keywords,
                available?"":i18n::text("Missing file"),choice.detail,choice.priority});
        }
        auto result=picker_.draw_result(shell,rows,blocked || scope!=picker_scope_,
            "Find project images","No matching images",{},true,multiple_?"Open Selected Slides":nullptr);
        std::vector<Id> images;
        if(result) {
            if(!result->id.empty())result->ids.push_back(std::move(result->id));
            for(const auto& id:result->ids) {
                const auto choice=std::find_if(choices_.begin(),choices_.end(),[&](const Choice& row){return row.id==id;});
                if(choice==choices_.end()) {images.clear();break;}
                images.push_back(choice->image);
            }
        }
        if(!active())choices_.clear();
        return images;
    }
    static Id gesture_image(std::uint64_t scope,const SlideSession::EditorLayout::Group& group,std::string_view target) {
        const auto at=std::find_if(group.tabs.begin(),group.tabs.end(),[&](Id image) {return id(scope,image)==target;});
        return at==group.tabs.end()?0:*at;
    }
    void request_menu(RmlShell& shell,std::uint64_t scope,std::size_t group,Id image) {
        menu_target_=MenuTarget{scope,group,image};
        shell.workbench().focus_control(tab_control(scope,image,group));
        tab_menu_.request();
    }
    std::optional<SlideSession::EditorLayout> draw_menu(RmlShell& shell,std::uint64_t scope,
            const SlideSession& session,bool blocked) {
        if(!tab_menu_.active() || !menu_target_)return {};
        const auto [epoch,group,image]=*menu_target_;
        const auto& current=session.editors();
        const bool stale=epoch!=scope || current.location(image)!=group;
        auto rows=stale?std::vector<rmlui_visual::CommandContribution>{}:rmlui_visual::editor_tab_menu(current,image);
        for(auto& row:rows)row.title=i18n::text(row.title.data());
        const auto anchor=shell.workbench().bounds(tab_control(epoch,image,group));
        auto result=tab_menu_.draw(shell,rows,blocked || stale,"Tab Actions","No matches",anchor);
        if(!tab_menu_.active())menu_target_.reset();
        if(!result)return {};
        auto next=current;
        if(rmlui_visual::apply_editor_tab_action(next,image,group,*result))return next;
        return {};
    }
    float place_tabs(RmlShell& shell,std::uint64_t scope,std::size_t group,const SlideSession& session,
            const std::vector<ProjectImage>& catalogue,float x,float y,float width,bool blocked,Id dirty_image=0) {
        const auto& editors=session.editors();
        const auto& content=editors.group(group);
        std::vector<rmlui_visual::EditorTab> tabs;
        for(const auto image:content.tabs)if(const auto* row=find(catalogue,image)) {
            const bool selected=image==content.selected;
            tabs.push_back({id(scope,image),title(*row),selected,editors.pinned(image),row->available || selected,
                dirty_image && image==dirty_image});
        }
        const auto header=rmlui_visual::editor_tab_header(tabs,i18n::text("More tabs"),i18n::text("Close Slide Tab"),blocked);
        const auto mount_id=mount(group);
        const auto height=shell.workbench().place_view_header(header,x,y,std::max(1.f,width),0,mount_id,true);
        if(layout_trace) {
            LayoutSurface surface(mount_id.c_str());
            for(const auto& item:header) {
                const auto box=shell.workbench().bounds(rmlui_visual::view_mount_control_id(mount_id,item.id));
                if(box.width<=0 || box.height<=0)continue;
                const ImRect rect{{box.x,box.y},{box.x+box.width,box.y+box.height}};
                const auto before=layout_trace->items.size();
                trace_layout(LayoutKind::TextButton,item.title.c_str(),Icon::Info,&rect);
                if(layout_trace->items.size()>before)layout_trace->items.back().command=item.id;
            }
        }
        return height;
    }
};

}
