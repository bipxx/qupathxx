#pragma once

#include "gui_project_preferences.hpp"
#include "qupathxx/project.hpp"
#include <rmlui_visual/editor_groups.hpp>

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>

namespace qpx::ui {

inline constexpr auto slide_tab_mount="slide-tabs";
inline constexpr auto other_slide_tab_mount="slide-tabs-right";

// Navigation belongs to the desktop session. The project is still the
// authority for image membership and the saved scientific data.
class SlideSession {
public:
    using Id=std::uint64_t;
    using EditorLayout=rmlui_visual::EditorGroups<Id>;
    struct State {
        std::optional<ProjectView> camera;
        std::vector<Id> selected;
        Id primary=0;
    };
    static constexpr auto preference_marker="; qupathxx slide-session-v1=";
    static constexpr std::size_t max_profiles=4, max_bytes=128*1024;

private:
    EditorLayout editors_;
    std::vector<Id> recent_,closed_;
    std::map<Id,State> states_;

    static void promote(std::vector<Id>& list,Id id) {
        list.erase(std::remove(list.begin(),list.end(),id),list.end());
        list.insert(list.begin(),id);
        if(list.size()>64)list.pop_back();
    }
    static std::string key(const Project& project) {
        if(project.path().empty() || !project.generation() || !project.recovery_source().empty())return {};
        return ProjectPreferences::encode(project.path())+" "+project.identity()+" ";
    }
    static void write_ids(std::ostream& out,const std::vector<Id>& ids) {
        out<<' '<<ids.size();
        for(const auto id:ids)out<<' '<<id;
    }
    static bool read_ids(std::istream& in,std::vector<Id>& ids) {
        std::size_t count=0;
        if(!(in>>count) || count>max_bytes/2)return false;
        for(std::size_t i=0;i<count;++i) {
            Id id=0;
            if(!(in>>id) || !id)return false;
            ids.push_back(id);
        }
        return true;
    }
    static std::optional<SlideSession> parse(std::string_view payload,const Project& project,Id& preferred) {
        std::istringstream in{std::string(payload)};
        in.imbue(std::locale::classic());
        SlideSession next;
        Id generation=0,active=0;
        std::size_t count=0;
        std::vector<Id> tabs;
        if(!(in>>generation>>active) || generation!=project.generation() ||
                !read_ids(in,tabs) || !read_ids(in,next.recent_) || !read_ids(in,next.closed_) ||
                !(in>>count) || count>max_bytes/2)return {};
        for(std::size_t i=0;i<count;++i) {
            Id id=0;
            State state;
            ProjectView view;
            int mode=0;
            if(!(in>>id>>view.center.x>>view.center.y>>view.zoom>>mode>>view.display.black>>
                    view.display.white>>view.display.gamma>>state.primary) || !id ||
                    mode<int(DisplayMode::RGB) || mode>int(DisplayMode::Blue) || !read_ids(in,state.selected))return {};
            view.display.mode=static_cast<DisplayMode>(mode);
            try {view.validate();}catch(const std::invalid_argument&) {return {};}
            state.camera=view;
            if(!next.states_.emplace(id,std::move(state)).second)return {};
        }
        if(active && std::find(tabs.begin(),tabs.end(),active)==tabs.end())return {};
        EditorLayout::Groups groups;
        std::vector<EditorLayout::Group> dynamic_groups;
        std::string grid_serialized;
        bool use_dynamic_grid=false;
        std::size_t focused=0;
        std::set<Id> pins;
        std::string extra;
        if(in>>extra) {
            if(extra=="editor-groups/1") {
                if(!(in>>focused) || focused>=groups.size())return {};
                std::vector<Id> indexed_tabs, pinned;
                for(auto& group:groups) {
                    if(!(in>>group.selected) || !read_ids(in,group.tabs))return {};
                    indexed_tabs.insert(indexed_tabs.end(),group.tabs.begin(),group.tabs.end());
                }
                if(!read_ids(in,pinned) || (in>>extra) || indexed_tabs!=tabs || groups[focused].selected!=active)return {};
                pins.insert(pinned.begin(),pinned.end());
                if(pins.size()!=pinned.size() || !next.editors_.restore(groups,focused,pins))return {};
            } else if(extra=="editor-groups/2") {
                std::size_t group_count=0;
                if(!(in>>focused>>group_count) || group_count<EditorLayout::count || group_count>32 ||
                        focused>=group_count)return {};
                dynamic_groups.resize(group_count);
                std::vector<Id> indexed_tabs, pinned;
                for(auto& group:dynamic_groups) {
                    if(!(in>>group.selected) || !read_ids(in,group.tabs))return {};
                    indexed_tabs.insert(indexed_tabs.end(),group.tabs.begin(),group.tabs.end());
                }
                if(!read_ids(in,pinned))return {};
                std::getline(in>>std::ws,grid_serialized);
                if(grid_serialized.empty() || indexed_tabs!=tabs || dynamic_groups[focused].selected!=active)return {};
                pins.insert(pinned.begin(),pinned.end());
                if(pins.size()!=pinned.size() ||
                        !next.editors_.restore_grid(dynamic_groups,focused,pins,grid_serialized))return {};
                use_dynamic_grid=true;
            } else return {};
        } else {
            // Legacy sessions stored a single list and the active image.
            groups[0]={std::move(tabs),active};
        }
        const auto catalogue=project.images();
        const auto image=[&](Id id)->const ProjectImage* {
            const auto it=std::lower_bound(catalogue.begin(),catalogue.end(),id,
                [](const auto& row,Id value){return row.id<value;});
            return it!=catalogue.end() && it->id==id && it->available?&*it:nullptr;
        };
        auto clean_list=[&](std::vector<Id>& list) {
            std::set<Id> seen;
            list.erase(std::remove_if(list.begin(),list.end(),[&](Id id) {
                return !image(id) || !seen.insert(id).second;
            }),list.end());
        };
        clean_list(next.recent_);
        clean_list(next.closed_);
        for(auto at=pins.begin();at!=pins.end();) {
            if(!image(*at))at=pins.erase(at);
            else ++at;
        }
        if(use_dynamic_grid) {
            rmlui_visual::Grid cleaned_grid;
            const bool grid_ok=cleaned_grid.restore(grid_serialized);
            std::vector<Id> fallback_tabs;
            for(std::size_t idx=0;idx<dynamic_groups.size();++idx) {
                auto& group=dynamic_groups[idx];
                clean_list(group.tabs);
                fallback_tabs.insert(fallback_tabs.end(),group.tabs.begin(),group.tabs.end());
                if(std::find(group.tabs.begin(),group.tabs.end(),group.selected)==group.tabs.end())
                    group.selected=group.tabs.empty()?0:group.tabs.front();
                if(grid_ok && group.tabs.empty())cleaned_grid.remove(std::to_string(idx));
            }
            if(dynamic_groups[focused].tabs.empty()) {
                for(std::size_t idx=0;idx<dynamic_groups.size();++idx) {
                    if(!dynamic_groups[idx].tabs.empty()) {focused=idx;break;}
                }
            }
            const auto updated_grid=grid_ok?cleaned_grid.serialize():grid_serialized;
            if(!next.editors_.restore_grid(std::move(dynamic_groups),focused,std::move(pins),updated_grid)) {
                EditorLayout::Groups fallback;
                fallback[0]={fallback_tabs,fallback_tabs.empty()?0:fallback_tabs.front()};
                if(!next.editors_.restore(std::move(fallback),0,{}))return {};
            }
        } else {
            for(auto* list:{&groups[0].tabs,&groups[1].tabs})clean_list(*list);
            for(auto& group:groups) {
                if(std::find(group.tabs.begin(),group.tabs.end(),group.selected)==group.tabs.end())
                    group.selected=group.tabs.empty()?0:group.tabs.front();
            }
            if(groups[focused].tabs.empty() && !groups[1-focused].tabs.empty())focused=1-focused;
            if(!next.editors_.restore(std::move(groups),focused,std::move(pins)))return {};
        }
        for(auto it=next.states_.begin();it!=next.states_.end();) {
            const auto* row=image(it->first);
            if(!row || static_cast<double>(std::max(row->width,row->height))*it->second.camera->zoom>
                    std::numeric_limits<float>::max()/4)it=next.states_.erase(it);
            else ++it;
        }
        preferred=next.editors_.active();
        return next;
    }

public:
    const EditorLayout& editors() const {return editors_;}
    bool resize_editor_sash(std::string_view sash_id,float delta,rmlui_visual::Rect rect,float scale) {
        return editors_.resize_sash(sash_id,delta,rect,scale);
    }
    bool reset_editor_sash(std::string_view sash_id) {return editors_.reset_sash(sash_id);}
    const std::vector<Id>& closed() const {return closed_;}
    bool contains(Id id) const {return editors_.location(id).has_value();}
    std::size_t priority(Id id) const {
        const auto it=std::find(recent_.begin(),recent_.end(),id);
        return it==recent_.end()?0:static_cast<std::size_t>(recent_.end()-it);
    }
    void open(Id id) {
        if(!editors_.open(id))return;
        promote(recent_,id);
        closed_.erase(std::remove(closed_.begin(),closed_.end(),id),closed_.end());
    }
    void apply_editor_layout(EditorLayout next) {
        for(std::size_t index=0;index<editors_.group_count();++index)
            for(const auto id:editors_.group(index).tabs)if(!next.location(id))promote(closed_,id);
        closed_.erase(std::remove_if(closed_.begin(),closed_.end(),[&](Id id){return next.location(id).has_value();}),closed_.end());
        if(next.active() && next.active()!=editors_.active())promote(recent_,next.active());
        editors_=std::move(next);
    }
    void forget(Id id) {
        editors_.close(id);
        for(auto* list:{&recent_,&closed_})list->erase(std::remove(list->begin(),list->end(),id),list->end());
        states_.erase(id);
    }
    State& state(Id id) {return states_[id];}
    const State* find(Id id) const {
        const auto it=states_.find(id);
        return it==states_.end()?nullptr:&it->second;
    }
    Id restore(const std::vector<std::string>& profiles,const Project& project,bool allow_restore) {
        *this={};
        const auto prefix=key(project);
        if(allow_restore && !prefix.empty())for(const auto& record:profiles) {
            if(record.size()>max_bytes || record.compare(0,prefix.size(),prefix)!=0)continue;
            Id preferred=0;
            if(auto restored=parse(std::string_view(record).substr(prefix.size()),project,preferred)) {
                *this=std::move(*restored);
                return preferred;
            }
        }
        const auto initial=project.active_image();
        open(initial);
        return initial;
    }
    void remember(std::vector<std::string>& profiles,const Project& project,Id active) const {
        const auto prefix=key(project);
        if(prefix.empty() || project.dirty() || editors_.active()!=active)return;
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out<<prefix<<project.generation()<<' '<<active;
        std::vector<Id> tabs;
        for(std::size_t idx=0;idx<editors_.group_count();++idx) {
            const auto& grp=editors_.group(idx).tabs;
            tabs.insert(tabs.end(),grp.begin(),grp.end());
        }
        const auto& right=editors_.group(1).tabs;
        write_ids(out,tabs);
        write_ids(out,recent_);
        write_ids(out,closed_);
        std::set<Id> kept(tabs.begin(),tabs.end());
        kept.insert(recent_.begin(),recent_.end());
        kept.insert(closed_.begin(),closed_.end());
        const auto count=std::count_if(kept.begin(),kept.end(),[&](Id id) {
            const auto* item=find(id);
            return item && item->camera.has_value();
        });
        out<<' '<<count<<std::setprecision(std::numeric_limits<double>::max_digits10);
        for(const auto id:kept) {
            const auto* item=find(id);
            if(!item || !item->camera)continue;
            const auto& view=*item->camera;
            out<<' '<<id<<' '<<view.center.x<<' '<<view.center.y<<' '<<view.zoom<<' '<<int(view.display.mode)
                <<' '<<view.display.black<<' '<<view.display.white<<' '<<view.display.gamma<<' '<<item->primary;
            write_ids(out,item->selected);
            if(out.tellp()>static_cast<std::streamoff>(max_bytes))return;
        }
        EditorLayout canonical;
        bool is_canonical=editors_.group_count()==EditorLayout::count && editors_.focused()<EditorLayout::count;
        if(is_canonical) {
            is_canonical=canonical.restore({editors_.group(0),editors_.group(1)},editors_.focused(),editors_.pins()) &&
                editors_.grid().serialize()==canonical.grid().serialize();
        }
        if(!is_canonical) {
            out<<" editor-groups/2 "<<editors_.focused()<<' '<<editors_.group_count();
            for(std::size_t index=0;index<editors_.group_count();++index) {
                const auto& group=editors_.group(index);
                out<<' '<<group.selected;
                write_ids(out,group.tabs);
            }
            const auto& pins=editors_.pins();
            write_ids(out,std::vector<Id>(pins.begin(),pins.end()));
            out<<' '<<editors_.grid().serialize();
        } else if(!right.empty() || !editors_.pins().empty() || editors_.focused()!=0) {
            out<<" editor-groups/1 "<<editors_.focused();
            for(std::size_t index=0;index<EditorLayout::count;++index) {
                const auto& group=editors_.group(index);
                out<<' '<<group.selected;
                write_ids(out,group.tabs);
            }
            const auto& pins=editors_.pins();
            write_ids(out,std::vector<Id>(pins.begin(),pins.end()));
        }
        auto value=out.str();
        if(value.size()>max_bytes)return;
        profiles.erase(std::remove_if(profiles.begin(),profiles.end(),[&](const auto& record) {
            return record.compare(0,prefix.size(),prefix)==0;
        }),profiles.end());
        profiles.insert(profiles.begin(),std::move(value));
        if(profiles.size()>max_profiles)profiles.resize(max_profiles);
    }
};

}
