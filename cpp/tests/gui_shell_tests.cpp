#include "gui_translation_trace.hpp"
#include "../gui_shell.hpp"
#include "../gui_fonts.hpp"
#include "../gui_i18n.hpp"
#include "../gui_design_system.hpp"
#include "../gui_workflow_ui.hpp"
#include "qupathxx/core.hpp"
#include "qupathxx/project.hpp"
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
using namespace qpx::ui;
static void check(bool ok,const std::string& reason) {if(!ok) throw std::runtime_error(reason);}
static std::string read(const std::filesystem::path& p) {std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
static void write(const std::filesystem::path& p,const std::string& s) {std::ofstream f(p,std::ios::binary);f<<s;check(bool(f),"fixture write");}
#include "gui_workbench_action_checks.hpp"
#include "gui_macro_recorder_checks.hpp"
#include "gui_segmentation_command_checks.hpp"
#include "gui_view_header_checks.hpp"
#include "gui_panel_alignment_checks.hpp"
#include "gui_activity_collection_checks.hpp"
#include "gui_quick_pick_checks.hpp"
#include "gui_sidebar_mount_checks.hpp"
#include "gui_extension_checks.hpp"
#include "gui_project_action_checks.hpp"
#include "gui_annotation_tree_checks.hpp"
#include "gui_collection_controls_checks.hpp"
#include "gui_contextual_analysis_checks.hpp"
#include "gui_command_center_checks.hpp"
#include "gui_extension_lifecycle_checks.hpp"
#include "gui_declarative_extension_checks.hpp"
#include "gui_view_stack_checks.hpp"
#include "gui_slide_session_checks.hpp"
#include "gui_widget_management_checks.hpp"
#include "gui_settings_checks.hpp"
#include "gui_accessibility_checks.hpp"
#include "gui_components_checks.hpp"
static void click(RmlShell& shell,ShellCommand c) {
    const auto b=shell.bounds(c);check(b.width>0 && b.height>0,"empty button bounds");
    shell.input({b.x+b.width/2,b.y+b.height/2,0,true,false});
    shell.input({b.x+b.width/2,b.y+b.height/2,0,false,true});
}
static void contrast_contract(RmlShell& shell,const ShellSnapshot& state,
        const std::array<std::string,shell_command_count>& labels) {
    const rmlui_visual::ContrastColors dark{0x121721,0xffed9d,0x26551a,0xffffff,0xa8a4a0};
    const rmlui_visual::ContrastColors light{0xfff8e1,0x251a0b,0x44238c,0xfffffc,0x5d5655};
    const auto colors_in=[](const ShellRect& box,std::uint32_t rgb) {
        const int w=static_cast<int>(box.width),h=static_cast<int>(box.height);
        check(w>0 && h>0,"Contrast control must be visible");
        std::vector<unsigned char> pixels(std::size_t(w)*h*4);
        glReadPixels(static_cast<int>(box.x),800-static_cast<int>(box.y)-h,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        std::size_t count=0;
        for(std::size_t i=0;i<pixels.size();i+=4)
            if(((std::uint32_t(pixels[i])<<16)|(std::uint32_t(pixels[i+1])<<8)|pixels[i+2])==rgb)++count;
        return count;
    };
    const auto present=[&](std::optional<rmlui_visual::ContrastColors> palette) {
        shell.update(1100,800,2,true,state,labels,1,palette);
        shell.workbench().place_rail(0,56,700);
        shell.workbench().place_toolbar(200,56,880);
        glClearColor(.33f,.29f,.37f,1);glClear(GL_COLOR_BUFFER_BIT);
        shell.workbench().render(1100,800);
    };
    const auto generation=shell.workbench().generation();
    present(dark);
    check(shell.focus_control(ShellCommand::Ellipse),"Focus a retained toolbar control in contrast mode");
    present(dark);
    const auto ellipse=shell.bounds(ShellCommand::Ellipse);
    check(colors_in({ellipse.x+8,ellipse.y+2,ellipse.width-16,4},dark.text)>8,
        "The retained toolbar lost its contrast keyboard focus ring");
    check(colors_in(shell.bounds(ShellCommand::Project),dark.highlight)>100,
        "The selected activity lost its contrast color");

    const std::vector<rmlui_visual::CommandContribution> rows{{"first","First reader"},{"exact","Exact reader"}};
    shell.workbench().open_quick_pick({"Find image readers","No matching readers"});
    const auto place=[&]{shell.workbench().place_quick_pick(rows,{310,170,480,360});shell.workbench().render_quick_pick(1100,800);};
    place();
    shell.workbench().input_quick_pick({{},U"Exact",{}});
    place();
    const auto row=shell.workbench().quick_pick_bounds("exact");
    check(colors_in(row,dark.highlight)>100 && colors_in(row,dark.highlight_text)>5,
        "Quick Pick failed to pair custom selection foreground and background");
    present(light);
    place();
    check(colors_in(shell.workbench().quick_pick_bounds("exact"),light.highlight)>100 &&
        colors_in(shell.workbench().quick_pick_bounds("exact"),light.highlight_text)>5 && shell.workbench().quick_pick_bounds("first").width==0,
        "Changing the live contrast palette lost the new selection colors or the query");
    shell.workbench().input_quick_pick({{},{},{rmlui_visual::QuickPickKey::Accept}});
    const auto choice=shell.workbench().take_quick_pick_result();
    check(choice && choice->id=="exact","Changing contrast retargeted the picker");
    shell.workbench().close_quick_pick();
    present({});
    check(shell.workbench().generation()==generation && colors_in(shell.bounds(ShellCommand::Annotations),design::light.bg_primary)>100,
        "Disabling contrast should restore the configured light theme in place");
    std::cout<<"Retained contrast passed focus, selected foreground/background, live Quick Pick, exact choice, and theme restore\n";
}
static void shell_contract(const std::filesystem::path& directory) {
    check(glfwInit(),"GLFW initialization");glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3);glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3);
    auto* window=glfwCreateWindow(1100,800,"RmlUi contract",nullptr,nullptr);check(window,"GLFW window");glfwMakeContextCurrent(window);
    ImGui::CreateContext();ImGui::GetIO().IniFilename=nullptr;ImGui::GetIO().DisplaySize={1100,800};
    ImGui::GetIO().Fonts->AddFontDefault();unsigned char* pixels=nullptr;int w,h;ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    ImGui::NewFrame();
    const auto source=qpx::detail::gui_font_directory().parent_path()/"ui";
    const auto resources=directory/"editable-ui";std::filesystem::create_directories(resources);
    const auto rml=read(source/"workspace.rml"),css=read(source/"workspace.rcss");
    write(resources/"workspace.rml",rml);write(resources/"workspace.rcss",css);
    {
        RmlShell shell(window,resources);ShellSnapshot state;
        state.controls.fill({true,false,true});
        state.controls[static_cast<std::size_t>(ShellCommand::Select)].selected=true;
        const auto enable=[&](ShellCommand command,bool enabled) {state.controls[static_cast<std::size_t>(command)].enabled=enabled;};
        std::array<std::string,shell_command_count> labels;labels.fill("Command");
        auto& wb=shell.workbench();
        wb.set_activity({{"project","Project","",true},{"image","Image",""},
            {"annotations","Annotations",""},{"workflow","Workflow",""}});
        for(float framebuffer:{1.f,2.f}) for(float scale:{1.f,2.f}) for(float toolbar_width:{700.f,220.f}) {
            shell.update(1100,800,scale,false,state,labels,framebuffer);wb.place_rail(0,24*scale,700);
            const auto height=wb.place_toolbar(400,24*scale,toolbar_width);
            check(std::abs(wb.rail_width()-48*scale)<1,"RML rail DPI geometry");
            const auto primary=shell.bounds(ShellCommand::Project),utility=shell.bounds(ShellCommand::Settings);
            check(std::abs(primary.width-48*scale)<1 && std::abs(primary.height-48*scale)<1,"full-row navigation target");
            check(std::abs(utility.y+utility.height-(24*scale+700))<1,"settings stays at activity footer");
            check(height>=28*scale && height<(toolbar_width<700?300:140)*scale,"toolbar wrapping/height");
            for(int i=0;i<static_cast<int>(ShellCommand::Count);++i) {
                const auto c=static_cast<ShellCommand>(i);
                if(c>=ShellCommand::Select && c<=ShellCommand::ResetLayout) {
                    const auto b=shell.bounds(c);
                    check(b.x>=399.5f && b.x+b.width<=400+toolbar_width+.5f && b.y>=24*scale-.5f && b.y+b.height<=24*scale+height+.5f,"wrapped toolbar group clipped a command");
                }
                click(shell,c);auto commands=shell.take_commands();
                check(commands.size()==1 && commands.front()==c,"typed click command "+std::to_string(i));
            }
        }
        shell.update(1100,800,1,false,state,labels);wb.place_rail(0,24,700);wb.place_toolbar(400,24,700);
        // Inspect measured command bounds, independent of group gaps or order.
        const auto bg=qpx::ui::design::color(qpx::ui::design::dark.bg_secondary);
        glClearColor(bg.x,bg.y,bg.z,1);glClear(GL_COLOR_BUFFER_BIT);wb.render(1100,800);
        for(int i=static_cast<int>(ShellCommand::Select);i<=static_cast<int>(ShellCommand::ResetLayout);++i) {
            const auto b=shell.bounds(static_cast<ShellCommand>(i));const int x=static_cast<int>(b.x+2),y=static_cast<int>(b.y+2),w=static_cast<int>(b.width-4),h=static_cast<int>(b.height-4);
            std::vector<unsigned char> pixels(std::size_t(w)*h*4);glReadPixels(x,800-y-h,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            int ink=0;for(std::size_t p=0;p<pixels.size();p+=4)ink+=std::abs(int(pixels[p])-22)+std::abs(int(pixels[p+1])-22)+std::abs(int(pixels[p+2])-22)>100;
            check(ink>5,"invisible measured toolbar icon "+std::to_string(i));
        }
        shell.input({-std::numeric_limits<float>::max(),-std::numeric_limits<float>::max()});
        shell.input({std::numeric_limits<float>::quiet_NaN(),0});check(shell.take_commands().empty(),"off-window pointer sentinel");
        click(shell,ShellCommand::Project);shell.take_commands();check(wb.keyboard_active(),"shell keyboard focus");
        ShellInput key;key.x=22;key.y=42;key.tab=true;shell.input(key);key.tab=false;key.enter=true;shell.input(key);
        check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Image},"Tab/Enter keyboard activation");
        key.enter=false;key.tab=true;key.shift=true;shell.input(key);key.tab=false;key.shift=false;key.space=true;shell.input(key);
        check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Project},"Shift+Tab/Space keyboard activation");
        const auto original=shell.bounds(ShellCommand::Undo);const auto generation=wb.generation();
        write(resources/"workspace.rml","<rml><head></head><body id=\"broken\" /></rml>");
        check(!wb.reload() && wb.generation()==generation && !wb.error().empty(),"invalid RML must retain live document");
        click(shell,ShellCommand::Undo);check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Undo},"failed reload retained event listeners");
        check(shell.bounds(ShellCommand::Undo).x==original.x,"failed reload retained geometry");
        write(resources/"workspace.rml",rml);write(resources/"workspace.rcss",css+"\n button { qupathxx-invalid: 7dp; }\n");
        check(!wb.reload() && wb.generation()==generation,"invalid RCSS must retain live document");
        click(shell,ShellCommand::Undo);check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Undo},"failed stylesheet reload retained commands");
        write(resources/"workspace.rcss",css+"\n button { width: ${missing-role}dp; }\n");
        check(!wb.reload() && wb.generation()==generation,"unknown style token retains the live document");
        write(resources/"workspace.rml",rml);write(resources/"workspace.rcss",css+"\n.activity { width: 52dp; }\n");
        check(wb.reload() && wb.generation()==generation+1 && wb.error().empty(),"valid resource reload");
        check(std::abs(wb.rail_width()-52)<1,"reload actually changes layout");
        enable(ShellCommand::Objects,false);shell.update(1100,800,1,false,state,labels);click(shell,ShellCommand::Objects);check(shell.take_commands().empty(),"disabled visibility toggle");
        state.blocked=true;shell.update(1100,800,1,true,state,labels);click(shell,ShellCommand::Undo);check(shell.take_commands().empty(),"modal blocked commands");
        state.blocked=false;enable(ShellCommand::Undo,false);enable(ShellCommand::Rectangle,false);shell.update(1100,800,1,true,state,labels);
        click(shell,ShellCommand::Rectangle);check(shell.take_commands().empty(),"empty document blocked scientific command");
        click(shell,ShellCommand::ResetLayout);check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::ResetLayout},"empty document retains layout command");
        click(shell,ShellCommand::Settings);check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Settings},"settings available without an image");
        auto legacy=rml;const auto version=legacy.find("schema=\"3\"");check(version!=std::string::npos,"current resource schema");legacy.replace(version,10,"schema=\"1\"");
        const std::string slot="<div id=\"activity-views\" class=\"activity-views\" />";
        const auto activity=legacy.find(slot);check(activity!=std::string::npos,"current activity slot");
        legacy.replace(activity,slot.size(),"<div class=\"activity-views\"><button id=\"project\"><qpx-icon name=\"project\" /></button></div>");
        const auto settings=legacy.find("<button id=\"settings\"");const auto settings_end=legacy.find("</button>",settings);
        check(settings!=std::string::npos && settings_end!=std::string::npos,"settings control in schema2");legacy.erase(settings,settings_end+9-settings);
        const auto eye=legacy.find("<button id=\"objects\"");const auto eye_end=legacy.find("</button>",eye);check(eye!=std::string::npos && eye_end!=std::string::npos,"objects control in schema3");legacy.erase(eye,eye_end+9-eye);
        write(resources/"workspace.rml",legacy);write(resources/"workspace.rcss",css);
        check(wb.reload() && shell.bounds(ShellCommand::Settings).width==0,"schema1 resources retain legacy command compatibility");
        click(shell,ShellCommand::Project);check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Project},"legacy document routes native pane command");
        auto schema2=rml;schema2.replace(schema2.find("schema=\"3\""),10,"schema=\"2\"");const auto eye2=schema2.find("<button id=\"objects\"");schema2.erase(eye2,schema2.find("</button>",eye2)+9-eye2);write(resources/"workspace.rml",schema2);check(wb.reload() && shell.bounds(ShellCommand::Objects).width==0,"schema2 resources tolerate absent objects control");
        auto missing=rml;const auto missing_eye=missing.find("<button id=\"objects\"");missing.erase(missing_eye,missing.find("</button>",missing_eye)+9-missing_eye);write(resources/"workspace.rml",missing);check(!wb.reload(),"schema3 requires objects control");
        write(resources/"workspace.rml",rml);check(wb.reload(),"restore current resource schema");
        check(shell.bounds(static_cast<ShellCommand>(-1)).width==0 && shell.bounds(ShellCommand::Count).width==0,"unknown command refused");
        shell.update(1100,800,1,true,state,labels);click(shell,ShellCommand::Undo);check(shell.take_commands().empty(),"native undo availability");
        for(const auto& language:qpx::ui::i18n::languages) {
            labels.fill(language.native_name);shell.update(1100,800,1,true,state,labels);click(shell,ShellCommand::Project);shell.take_commands();wb.render(1100,800);
        }
        // A closed ellipse has no endpoint alpha. Its curved side edges must
        // retain intermediate coverage through the RmlUi bridge, at every DPI.
        enable(ShellCommand::Rectangle,true);
        for(bool light:{false,true})for(float scale:{1.f,1.25f,1.5f,2.f}) {
            shell.update(1100,800,scale,light,state,labels);wb.place_rail(0,28*scale,700);wb.place_toolbar(400,28*scale,700);
            shell.input({-std::numeric_limits<float>::max(),-std::numeric_limits<float>::max()});
            const auto& p=qpx::ui::design::palette(light?qpx::ui::design::Theme::Light:qpx::ui::design::Theme::Dark);
            const auto bg=qpx::ui::design::color(p.bg_secondary);glClearColor(bg.x,bg.y,bg.z,1);glClear(GL_COLOR_BUFFER_BIT);wb.render(1100,800);
            const auto b=shell.bounds(ShellCommand::Ellipse);const int x=static_cast<int>(b.x+2*scale),y=static_cast<int>(b.y+2*scale);
            const int w=static_cast<int>(b.width-4*scale),h=static_cast<int>(b.height-4*scale);
            std::vector<unsigned char> pixels(std::size_t(w)*h*4);glReadPixels(x,800-y-h,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            const int a=(p.bg_secondary>>16)&255,z=(p.text_secondary>>16)&255,lo=std::min(a,z)+4,hi=std::max(a,z)-4;
            int partial=0,levels=0;bool seen[256]{};
            for(std::size_t i=0;i<pixels.size();i+=4)if(pixels[i]>lo && pixels[i]<hi) {++partial;seen[pixels[i]]=true;}
            for(bool value:seen)levels+=value;
            check(partial>8 && levels>=5,"ellipse side-edge coverage lost at scale "+std::to_string(scale));
        }
        const auto old_tool=shell.bounds(ShellCommand::Ellipse);
        wb.set_toolbar_visible(false);
        check(shell.bounds(ShellCommand::Ellipse).width==0 && !wb.contains(old_tool.x+old_tool.width/2,old_tool.y+old_tool.height/2),"hidden slide toolbar intercepts docked tool input");
        click(shell,ShellCommand::Project);check(shell.take_commands()==std::vector<ShellCommand>{ShellCommand::Project},"activity navigation lost when slide toolbar is hidden");
        check(wb.reload() && shell.bounds(ShellCommand::Ellipse).width==0,"reload exposed a hidden toolbar");
        wb.place_toolbar(400,28,700);check(shell.bounds(ShellCommand::Ellipse).width>0,"slide toolbar did not return");
        contrast_contract(shell,state,labels);
        std::cout<<"RmlUi commands/DPI16 locales/reload/coverage/hidden-toolbar navigation passed\n";
    }
    ImGui::EndFrame();ImGui::DestroyContext();glfwDestroyWindow(window);glfwTerminate();
}
static void command_palette_contract(const std::filesystem::path& directory,
        const std::shared_ptr<qpx::Project>& project,qpx::GuiOptions options) {
    options.inputs.clear();
    options.layout_path=(directory/"command-palette.ini").u8string();
    const auto saved=project->generation();
    CommandTrace trace;
    trace.before_context=[](int frame) {
        auto& io=ImGui::GetIO();
        auto chord=[&](ImGuiKey key,bool pressed,bool shift) {
            io.AddKeyEvent(ImGuiMod_Ctrl,pressed);
            if(shift)io.AddKeyEvent(ImGuiMod_Shift,pressed);
            io.AddKeyEvent(key,pressed);
        };
        switch(frame) {
        case 3:chord(ImGuiKey_P,true,true);break;
        case 4:chord(ImGuiKey_P,false,true);break;
        case 7:io.AddInputCharactersUTF8("result csv");break;
        case 11:io.AddKeyEvent(ImGuiKey_Enter,true);break;
        case 12:io.AddKeyEvent(ImGuiKey_Enter,false);break;
        case 16:chord(ImGuiKey_B,true,true);break;
        case 17:chord(ImGuiKey_B,false,true);break;
        case 20:chord(ImGuiKey_P,true,true);break;
        case 21:chord(ImGuiKey_P,false,true);break;
        case 24:io.AddInputCharactersUTF8("primary side bar");break;
        case 27:io.AddKeyEvent(ImGuiKey_Escape,true);break;
        case 28:io.AddKeyEvent(ImGuiKey_Escape,false);break;
        }
    };
    bool popup_owned_keys=false,results_table=false;
    LayoutTrace rendered;
    trace.after_frame=[&](const auto& context,const auto&) {
        popup_owned_keys=context.dialog_open;
        results_table|=std::any_of(rendered.items.begin(),rendered.items.end(),[](const LayoutItem& item) {
            return item.surface=="task/tables" && item.caption=="Table";
        });
    };
    struct TraceGuard {
        CommandTrace* previous=command_trace;
        LayoutTrace* previous_layout=layout_trace;
        bool names=std::exchange(i18n::observe_surface_names,true);
        ~TraceGuard(){command_trace=previous;layout_trace=previous_layout;i18n::observe_surface_names=names;}
    } guard;
    command_trace=&trace;
    layout_trace=&rendered;
    const auto report=qpx::run_project_gui(project,34,{},options);
    const auto layout=read(directory/"command-palette.ini");
    check(report.canvas_visible && report.tiles_settled && project->generation()==saved,
        "palette navigation interrupted the slide or mutated the project");
    check(results_table && layout.find("; qupathxx workflow=measurements\n")!=std::string::npos,
        "Command Palette export did not open the Results table form and preserve the Workflow task");
    check(layout.find("; qupathxx panel-open=1\n")!=std::string::npos &&
        layout.find("; qupathxx panel-view=results\n")!=std::string::npos,
        "The result-table task must open the contributed bottom view");
    check(layout.find("; qupathxx primary-view=project\n")!=std::string::npos &&
          layout.find("; qupathxx sidebar-collapsed=secondary\n")!=std::string::npos,
        "secondary sidebar key changed the primary selection or did not collapse its own sidebar");
    check(!popup_owned_keys && layout.find("; qupathxx sidebar-collapsed=primary\n")==std::string::npos,
        "Escape did not dismiss the command palette without activating a result");
    options.layout_path.clear();
    trace.before_context=[input=trace.before_context](int frame) {if(frame<=7)input(frame);};
    qpx::run_project_gui(project,10,(directory/"command-palette-search.ppm").u8string(),options);
    check(popup_owned_keys && project->generation()==saved,"open palette preview did not retain focus or project identity");
    std::cout<<"Command Palette search/Enter/Escape and independent sidebar shortcut passed\n";
}

static void keyboard_focus_contract(const std::filesystem::path& directory,
        const std::shared_ptr<qpx::Project>& project,qpx::GuiOptions options) {
    options.inputs.clear();
    const auto layout_path=directory/"keyboard-focus.ini";
    options.layout_path=layout_path.u8string();
    auto layout=read(directory/"workspace.ini");
    const auto state=layout.find("; qupathxx view-layout=");
    if(state!=std::string::npos)layout.erase(state,layout.find('\n',state)+1-state);
    const auto closed=layout.find("panel-open=0");
    check(closed!=std::string::npos,"keyboard test starts from a saved docked layout");
    layout.replace(closed,std::string_view("panel-open=0").size(),"panel-open=1");
    write(layout_path,layout);
    const auto saved=read(directory/"source.qpxproj");
    const auto generation=project->generation();
    CommandTrace trace;
    WorkflowTrace workflow;
    LayoutTrace rendered;
    struct TraceGuard {
        CommandTrace* previous=command_trace;
        WorkflowTrace* previous_workflow=workflow_trace;
        LayoutTrace* previous_layout=layout_trace;
        bool names=std::exchange(i18n::observe_surface_names,true);
        ~TraceGuard(){command_trace=previous;workflow_trace=previous_workflow;layout_trace=previous_layout;i18n::observe_surface_names=names;}
    } guard;
    command_trace=&trace;
    workflow_trace=&workflow;
    layout_trace=&rendered;
    workflow.before_frame=[](int frame) {
        if(frame<68 || frame>74)return;
        if(const auto* project=ImGui::FindWindowByName("Project###Project and objects")) {
            const auto point=project->InnerRect.GetCenter();
            ImGui::GetIO().AddMousePosEvent(point.x,point.y);
        }
    };

    const auto focused_region=[&]() -> std::string_view {
        if(trace.retained_focus>=CommandId::Shell_Project && trace.retained_focus<=CommandId::Shell_Workflow)return "activity";
        if(trace.retained_focus!=CommandId::Count)return "toolbar";
        for(auto* window=ImGui::GetCurrentContext()->NavWindow;window;window=window->ParentWindow) {
            const std::string_view name=window->Name;
            if(name.find("###Project and objects")!=std::string_view::npos)return "primary";
            if(name=="Slide")return "slide";
            if(name.find("###Measurements and jobs")!=std::string_view::npos)return "secondary";
            if(name.find("###Workbench Bottom Panel")!=std::string_view::npos)return "panel";
            if(name.find("Workbench status")!=std::string_view::npos)return "status";
        }
        return "unrecognized";
    };

    int frame=0,cycle_down=-1;
    std::vector<std::string_view> visited;
    bool palette_owned_focus=false;
    trace.before_context=[&](int index) {
        frame=index;
        auto& io=ImGui::GetIO();
        const auto key=[&](ImGuiKey id,bool press,bool control=false,bool shift=false) {
            if(control)io.AddKeyEvent(ImGuiMod_Ctrl,press);
            if(shift)io.AddKeyEvent(ImGuiMod_Shift,press);
            io.AddKeyEvent(id,press);
        };
        if(frame==cycle_down+1 && cycle_down>=0)key(ImGuiKey_F6,false,true);
        if(frame>=5 && frame<=65 && frame%5==0 && (frame<=35 || focused_region()!="activity")) {
            key(ImGuiKey_F6,true,true);
            cycle_down=frame;
        }
        if(frame==70 || frame==71)key(ImGuiKey_Tab,frame==70);
        if(frame==75 || frame==76)key(ImGuiKey_P,frame==75,true,true);
        if(frame==84 || frame==85)key(ImGuiKey_Escape,frame==84);
        if(frame==94 || frame==95)key(ImGuiKey_F6,frame==94,true,true);
        if(frame==102 || frame==103)key(ImGuiKey_Enter,frame==102);
        if(frame==110 || frame==111)key(ImGuiKey_RightArrow,frame==110);
        if(frame==116 || frame==117)key(ImGuiKey_Enter,frame==116);
    };
    trace.after_frame=[&](const auto& context,const auto&) {
        if(frame>=8 && frame<=38 && (frame-8)%5==0)visited.push_back(focused_region());
        if(frame==69)check(trace.retained_focus==CommandId::Shell_Project,"keyboard reached the selected activity before a mouse click");
        if(frame==73) {
            const auto* hovered=ImGui::GetCurrentContext()->HoveredWindow;
            check(hovered && hovered->RootWindow->ID!=ImHashStr("Workspace") && hovered->RootWindow->ID!=ImHashStr("Slide"),
                "mouse pointer rests over a native inspector for the retained Tab check");
            check(trace.retained_focus==CommandId::Shell_Image,"Tab moves retained focus despite the native pointer target");
        }
        if(frame==81)palette_owned_focus=context.dialog_open && trace.retained_focus==CommandId::Count;
        if(frame==91)check(!context.dialog_open && trace.retained_focus==CommandId::Shell_Image,
            "Escape restores the exact pre-palette control");
        const auto panel_drawn=[&](std::string_view surface) {
            return std::any_of(rendered.items.begin(),rendered.items.end(),[&](const auto& item){return item.surface==surface;});
        };
        if(frame==100)check(focused_region()=="status" && !panel_drawn("panel/Jobs"),
            "reverse navigation reached the Status Bar with Results open");
        if(frame==107)check(panel_drawn("panel/Jobs"),"Enter from the Status Bar did not open Jobs");
        if(frame==121)check(panel_drawn("panel/Notifications"),"Right and Enter from the Status Bar did not open Notifications");
    };
    const auto report=qpx::run_project_gui(project,124,{},options);
    constexpr std::array<std::string_view,7> order={"activity","primary","toolbar","slide","secondary","panel","status"};
    check(visited.size()==order.size(),"collected every focus step");
    const auto first=std::find(order.begin(),order.end(),visited.front());
    check(first!=order.end(),"first focus region is a workbench region");
    for(std::size_t i=0;i<order.size();++i)
        check(visited[i]==order[(static_cast<std::size_t>(first-order.begin())+i)%order.size()],
            "unexpected workbench focus at step "+std::to_string(i)+": "+std::string(visited[i]));
    check(palette_owned_focus,"visible palette borrowed keyboard focus");
    check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
        std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5,"keyboard focus preserves the slide camera");
    check(project->generation()==generation && read(directory/"source.qpxproj")==saved,"keyboard focus preserves the saved project");
    std::cout<<"Keyboard focus across seven regions, status actions, pointer independence, palette restoration and camera passed\n";
}

static void keyboard_placement_contract(const std::filesystem::path& directory,
        const std::shared_ptr<qpx::Project>& project,qpx::GuiOptions options) {
    options.inputs.clear();
    const auto saved=read(directory/"source.qpxproj");
    const auto generation=project->generation();
    const auto moved=directory/"keyboard-move.ini";
    const auto portable=directory/"portable-layout.ini";
    write(moved,read(directory/"workspace.ini"));
    for(const bool reset:{false,true}) {
        const auto& layout=reset?portable:moved;
        options.layout_path=layout.u8string();
        if(reset)options.width=900;
        CommandTrace trace;
        struct TraceGuard {
            CommandTrace* previous=command_trace;
            ~TraceGuard(){command_trace=previous;}
        } guard;
        command_trace=&trace;
        int frame=0;
        trace.before_context=[&](int index) {
            frame=index;
            auto& io=ImGui::GetIO();
            switch(frame) {
            case 5:case 6:
                io.AddKeyEvent(ImGuiMod_Ctrl,frame==5);io.AddKeyEvent(ImGuiMod_Shift,frame==5);
                io.AddKeyEvent(ImGuiKey_P,frame==5);break;
            case 9:io.AddInputCharactersUTF8(reset?"ResetViewLocation":"MoveView");break;
            case 17:io.AddInputCharactersUTF8("Annotations");break;
            case 25:if(!reset)io.AddInputCharactersUTF8("Dock on right");break;
            case 12:case 20:io.AddKeyEvent(ImGuiKey_Enter,true);break;
            case 13:case 21:io.AddKeyEvent(ImGuiKey_Enter,false);break;
            case 28:case 29:if(!reset)io.AddKeyEvent(ImGuiKey_Enter,frame==28);break;
            }
        };
        trace.after_frame=[&](const auto&,const auto&) {
            if(frame!=37 && (!reset || frame!=4))return;
            const auto* slide=ImGui::FindWindowByName("Slide");
            const auto* annotations=ImGui::FindWindowByName("Annotations###Annotations");
            const auto* workflow=ImGui::FindWindowByName("Workflow###Measurements and jobs");
            check(slide && annotations && workflow && workflow->Pos.x>=slide->Pos.x+slide->Size.x-1,
                "moved layout retains the independent Workflow sidebar");
            const bool right=!reset || frame==4;
            check(right?annotations->DockId==workflow->DockId:annotations->Pos.x<slide->Pos.x,
                right?"Move View or portable reopen must dock Annotations on the right":"Reset View Location returns only Annotations to its default side");
            if(frame==37) {
                auto* focus=ImGui::GetCurrentContext()->NavWindow;
                while(focus && focus!=annotations)focus=focus->ParentWindow;
                check(focus==annotations,"view placement returns focus to the view");
            }
        };
        const auto report=qpx::run_project_gui(project,42,{},options);
        check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
            std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5,"view placement and narrow reopen preserve the slide camera");
        const auto data=read(layout);
        check(data.find("; qupathxx view-layout=rmlui-visual-layout/1 ")!=std::string::npos,"save a versioned workbench state");
        if(!reset) {
            const auto native=data.find("[Window]");
            check(native!=std::string::npos,"native settings exist alongside the portable layout");
            write(portable,data.substr(0,native));
        }
    }
    check(project->generation()==generation && read(directory/"source.qpxproj")==saved,"view placement preserves the saved project");
    std::cout<<"Command Palette move, narrow portable reopen, per-view reset and focus passed\n";
}

static void toolbar_overflow_contract(const std::filesystem::path& directory,
        const std::shared_ptr<qpx::Project>& project,qpx::GuiOptions options) {
    options.layout_path=(directory/"toolbar-overflow.ini").u8string();
    options.width=640;options.height=880;options.ui_scale=2;
    options.inputs.clear();
    write(std::filesystem::u8path(options.layout_path),"; qupathxx workspace layout v1\n; qupathxx language=fr\n; qupathxx sidebar=project\n");
    const auto path=std::filesystem::u8path(project->path());
    const auto saved=read(path);
    const auto generation=project->generation();
    workbench_action_checks::TraceScope observed;
    struct RestoreNames {
        bool old=std::exchange(i18n::observe_surface_names,true);
        ~RestoreNames(){i18n::observe_surface_names=old;}
    } names;
    const auto control=[&](std::string_view surface,std::string_view id) {
        return std::find_if(observed.layout.items.begin(),observed.layout.items.end(),[&](const auto& row) {
            return row.surface==surface && row.command==id;
        });
    };
    const auto hidden=action_id(CommandId::Shell_Polyline);
    int frame=0;
    ImVec2 point;
    std::string listed;
    observed.workflow.before_frame=[&](int number) {
        frame=number;
        auto& io=ImGui::GetIO();
        if(!frame) {glfwSwapInterval(0);io.ConfigInputTrickleEventQueue=false;}
        if(frame==5) {
            const auto more=control("slide/header",rmlui_visual::toolbar_overflow_id);
            check(more!=observed.layout.items.end(),"The narrow slide did not expose overflow");
            point=more->rect.GetCenter();
        }
        if(frame>=5 && frame<=7)io.AddMousePosEvent(point.x,point.y);
        if(frame==6 || frame==7)io.AddMouseButtonEvent(0,frame==6);
        if(frame==10)io.AddInputCharactersUTF8(hidden.data());
        if(frame==12 || frame==13)io.AddKeyEvent(ImGuiKey_Enter,frame==12);
    };
    observed.commands.after_frame=[&](const auto&,const auto&) {
        if(frame==4) {
            const auto title=control("slide/header",rmlui_visual::toolbar_title_id);
            const auto more=control("slide/header",rmlui_visual::toolbar_overflow_id);
            check(title!=observed.layout.items.end() && !title->caption.empty() && more!=observed.layout.items.end(),
                "A narrow slide lost its title or overflow control");
            check(title->rect.Max.x<=more->rect.Min.x+.5f &&
                title->rect.Min.y<more->rect.Max.y && more->rect.Min.y<title->rect.Max.y,
                "Title and overflow must stay in the same row without overlapping");
        }
        if(frame==9) {
            for(const auto& item:observed.layout.items)if(item.surface=="quick pick")
                listed+=" / "+item.command;
            check(!listed.empty(),"Clicking the visible overflow button did not open its picker");
        }
        if(frame==11)check(control("quick pick",hidden)!=observed.layout.items.end(),
            "The overflow picker lost the hidden drawing action: "+std::string(hidden)+listed);
        if(frame==16)check(observed.commands.tool==4,"Keyboard selection did not invoke the existing Polyline action");
    };
    const auto capture=directory/"toolbar-overflow.ppm";
    const auto report=qpx::run_project_gui(project,20,capture.u8string(),options);
    check(report.canvas_visible && report.tiles_settled && std::abs(report.final_center.x-440)<1e-8 &&
        std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5 &&
        project->generation()==generation && read(path)==saved,"Overflow command changed the camera or saved project");
    std::cout<<"French 200% narrow slide title, single-row tool overflow and exact keyboard Polyline dispatch passed\n";
}

int main(int argc,char** argv) {std::cout<<std::unitbuf;std::cerr<<std::unitbuf;
    try {
        const bool macro_only=(argc==2 && std::string_view(argv[1])=="--macro-recorder") ||
            (argc>2 && std::string_view(argv[2])=="--macro-recorder");
        const auto directory=argc>1 && !(argc==2 && macro_only)?std::filesystem::u8path(argv[1]):std::filesystem::temp_directory_path()/("qpx-rmlui-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if(macro_only) {gui_macro_recorder_checks::run(directory/"macro-recorder");return 0;}
        if(!std::getenv("QUPATHXX_TEST_GUI")) {std::cout<<"RmlUi GL tests skipped: opt-in QUPATHXX_TEST_GUI\n";return 0;}
#ifdef _WIN32
        if(argc>2 && std::string_view(argv[2])=="--accessibility") {
            accessibility_checks::run(directory);accessibility_checks::calibration(directory/"calibration");return 0;
        }
        if(argc>2 && std::string_view(argv[2])=="--calibration-accessibility") {accessibility_checks::calibration(directory);return 0;}
#endif
        if(argc>2 && std::string_view(argv[2])=="--workbench-actions") {workbench_action_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--segmentation-actions") {segmentation_command_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--analysis-publication") {segmentation_command_checks::publication_and_stains(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--exchange-actions") {workbench_action_checks::exchange(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--annotation-tree") {annotation_tree_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--collection-controls") {collection_controls_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--contextual-analysis") {contextual_analysis_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--stacked-views") {view_stack_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--declarative-extensions") {declarative_extension_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--extension-lifecycle") {extension_lifecycle_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--command-center") {command_center_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--slide-session") {slide_session_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--widget-management") {widget_management_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--settings") {settings_checks::run(directory);return 0;}
        if(argc>2 && std::string_view(argv[2])=="--components") {components_checks::run(directory);return 0;}
        const bool containers_only=argc>2 && std::string_view(argv[2])=="--view-containers";
        const bool alignment_only=argc>2 && std::string_view(argv[2])=="--panel-alignment";
        const bool activity_only=argc>2 && std::string_view(argv[2])=="--activity-collection";
        const bool quick_pick_only=argc>2 && std::string_view(argv[2])=="--quick-pick";
        const bool sidebars_only=argc>2 && std::string_view(argv[2])=="--sidebar-mounts";
        const bool extensions_only=argc>2 && std::string_view(argv[2])=="--ui-extensions";
        const bool project_actions_only=argc>2 && std::string_view(argv[2])=="--project-actions";
        const bool overflow_only=argc>2 && std::string_view(argv[2])=="--toolbar-overflow";
        std::filesystem::create_directories(directory);
        if(project_actions_only) {
            qpx::GuiOptions options;options.width=1100;options.height=800;options.docked_workspace=true;options.settle_tiles=true;
            project_action_checks::run(directory,options);
            return 0;
        }
        if(!containers_only && !alignment_only && !activity_only && !quick_pick_only &&
            !sidebars_only && !extensions_only && !overflow_only)shell_contract(directory);
        std::vector<std::uint8_t> pixels(1024*768*3);for(std::size_t i=0;i<pixels.size();i+=3) {pixels[i]=30;pixels[i+1]=120;pixels[i+2]=210;}
        auto doc=std::make_shared<qpx::Document>(qpx::Image(1024,768,std::move(pixels)));doc->add_rectangle({400,300,80,60});const auto objects=doc->object_count();
        auto project=std::make_shared<qpx::Project>();const auto image=project->add_document(doc);project->set_view(image,{{440,330},1.5,{}});
        const auto project_path=directory/"source.qpxproj";project->save_new(project_path.u8string());
        const auto before=read(project_path);const auto generation=project->generation();
        qpx::GuiOptions options;options.width=1100;options.height=800;options.docked_workspace=true;options.settle_tiles=true;options.layout_path=(directory/"workspace.ini").u8string();
        if(containers_only){view_header_checks::run(directory,project,options);return 0;}
        if(alignment_only){panel_alignment_checks::run(directory,project,options);return 0;}
        if(activity_only){activity_collection_checks::run(directory,project,options);return 0;}
        if(quick_pick_only){quick_pick_checks::run(directory,project,options);return 0;}
        if(sidebars_only){sidebar_mount_checks::run(directory,project,options);return 0;}
        if(extensions_only){extension_checks::run(directory,project,options);return 0;}
        if(overflow_only){toolbar_overflow_contract(directory,project,options);return 0;}
        qpx::GuiInput down;down.frame=4;down.kind=qpx::GuiInputKind::LeftDown;down.target=qpx::GuiInputTarget::Window;down.x=24./1100;down.y=196./800;
        auto up=down;up.frame=5;up.kind=qpx::GuiInputKind::LeftUp;options.inputs={down,up};
        auto report=qpx::run_project_gui(project,16,(directory/"workspace.ppm").u8string(),options);
        check(report.replay_complete && report.canvas_visible && report.tiles_settled,"integrated workspace replay/canvas");
        check(read(directory/"workspace.ini").find("; qupathxx sidebar=workflow\n")!=std::string::npos,"activity row selects the intended pane");
        check(doc->object_count()==objects && project->generation()==generation,"shell navigation mutated native objects/project generation");
        check(before==read(project_path),"shell navigation rewrote saved project");
        check(std::abs(report.final_center.x-440)<1e-8 && std::abs(report.final_center.y-330)<1e-8 && report.final_zoom==1.5,"shell navigation changed camera");
        std::ifstream capture(directory/"workspace.ppm",std::ios::binary);std::string magic;int width,height,max;capture>>magic>>width>>height>>max;capture.get();
        check(magic=="P6" && width==1100 && height==800 && max==255,"native framebuffer capture");
        const std::vector<unsigned char> framebuffer{std::istreambuf_iterator<char>(capture),{}};
        check(framebuffer.size()==static_cast<std::size_t>(width*height*3),"complete framebuffer");
        const auto canvas=report.canvas_content_bounds;const int x=static_cast<int>(canvas.x+70),y=static_cast<int>(canvas.y+90);
        const auto* rgb=framebuffer.data()+(y*width+x)*3;
        check(rgb[0]==30 && rgb[1]==120 && rgb[2]==210,"RmlUi compositing altered scientific image pixels");
        check(read(directory/"workspace.ini").find("; qupathxx sidebar=workflow\n")!=std::string::npos,"integrated activity click");
        std::cout<<"Native shell/camera/project identity/exact RGB passed; frame p95 "<<report.cpu_frame_p95_ms<<" ms\n";
        command_palette_contract(directory,project,options);
        keyboard_focus_contract(directory,project,options);
        keyboard_placement_contract(directory,project,options);
        toolbar_overflow_contract(directory,project,options);
        workbench_action_checks::run(directory/"actions");
        segmentation_command_checks::run(directory/"segmentation-actions");
        workbench_action_checks::exchange(directory/"exchange-actions");
        view_header_checks::run(directory,project,options);
        panel_alignment_checks::run(directory,project,options);
        activity_collection_checks::run(directory,project,options);
        quick_pick_checks::run(directory,project,options);
        sidebar_mount_checks::run(directory,project,options);
        extension_checks::run(directory,project,options);
        project_action_checks::run(directory/"project-actions",options);
        annotation_tree_checks::run(directory/"annotation-tree");
        collection_controls_checks::run(directory/"collection-controls");
        contextual_analysis_checks::run(directory/"contextual-analysis");
        slide_session_checks::run(directory/"slide-session");
        settings_checks::run(directory/"settings");
        view_stack_checks::run(directory/"stacked-views");
        declarative_extension_checks::run(directory/"declarative-extensions");
        extension_lifecycle_checks::run(directory/"extension-lifecycle");
        command_center_checks::run(directory/"command-center");
        widget_management_checks::run(directory/"widget-management");
        gui_macro_recorder_checks::run(directory/"macro-recorder");
        components_checks::run(directory/"components");
        if(argc>2) {
            const auto source=std::filesystem::u8path(argv[2]);const auto bytes=read(source);auto specimen=qpx::Project::open(source.u8string());
            options.inputs.clear();options.layout_path.clear();
            const auto preview=qpx::run_project_gui(specimen,20,(directory/"specimen.ppm").u8string(),options);
            check(preview.canvas_visible && preview.tiles_settled && preview.uploaded_tiles>0 && preview.project_error.empty(),"real specimen render");
            check(read(source)==bytes,"real specimen file identity");std::cout<<"Real specimen viewer/unchanged project passed\n";
        }
        return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
