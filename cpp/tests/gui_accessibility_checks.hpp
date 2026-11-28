#pragma once

#ifdef _WIN32
#include "../gui_analysis_inputs.hpp"
#include "../gui_desktop_context.hpp"
#include "qupathxx/project_batch.hpp"
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <ole2.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <atomic>
#include <future>
#include <thread>

namespace accessibility_checks {
using namespace qpx;
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

template<class Ready>
void wait_for(Ready&& ready,const char* message) {
    const auto limit=std::chrono::steady_clock::now()+6s;
    do {
        if(ready())return;
        std::this_thread::sleep_for(15ms);
    } while(std::chrono::steady_clock::now()<limit);
    throw std::runtime_error(message);
}

class Client {
    ComPtr<IUIAutomation> automation_;
    ComPtr<IUIAutomationElement> root_;
public:
    explicit Client(HWND window) {
        check(SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation),nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&automation_))),"Create Windows UI Automation client");
        check(SUCCEEDED(automation_->ElementFromHandle(window,&root_)) && root_,"Find native workbench window");
    }
    ComPtr<IUIAutomationElement> find(const wchar_t* text,PROPERTYID property=UIA_NamePropertyId,LONG type=0) {
        VARIANT value{};
        value.vt=VT_BSTR;value.bstrVal=SysAllocString(text);
        ComPtr<IUIAutomationCondition> match;
        const auto result=automation_->CreatePropertyCondition(property,value,&match);
        VariantClear(&value);
        check(SUCCEEDED(result),"Create UI Automation query");
        if(type) {
            value.vt=VT_I4;value.lVal=type;
            ComPtr<IUIAutomationCondition> control,combined;
            check(SUCCEEDED(automation_->CreatePropertyCondition(UIA_ControlTypePropertyId,value,&control)) &&
                SUCCEEDED(automation_->CreateAndCondition(match.Get(),control.Get(),&combined)),"Match the requested UI Automation role");
            match=std::move(combined);
        }
        ComPtr<IUIAutomationElement> element;
        check(SUCCEEDED(root_->FindFirst(TreeScope_Descendants,match.Get(),&element)),"Read the native accessibility tree");
        return element;
    }
    ComPtr<IUIAutomationElement> expect(const wchar_t* text,const char* message,PROPERTYID property=UIA_NamePropertyId,LONG type=0) {
        ComPtr<IUIAutomationElement> element;
        wait_for([&]{element=find(text,property,type);return bool(element);},message);
        return element;
    }
};

inline void invoke(IUIAutomationElement& element,const char* message="Invoke the exposed native action") {
    ComPtr<IUIAutomationInvokePattern> action;
    check(SUCCEEDED(element.GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&action))) &&
        action && SUCCEEDED(action->Invoke()),message);
}

inline ComPtr<IUIAutomationValuePattern> edit(IUIAutomationElement& element) {
    ComPtr<IUIAutomationValuePattern> value;
    check(SUCCEEDED(element.GetCurrentPatternAs(UIA_ValuePatternId,IID_PPV_ARGS(&value))) && value,
        "The native edit needs UI Automation Value support");
    return value;
}

inline std::wstring value(IUIAutomationValuePattern& edit) {
    BSTR raw=nullptr;
    if(FAILED(edit.get_CurrentValue(&raw)))return {};
    std::wstring text(raw,SysStringLen(raw));
    SysFreeString(raw);
    return text;
}

inline HRESULT set_value(IUIAutomationValuePattern& edit,const wchar_t* text) {
    const auto raw=SysAllocString(text);
    check(raw!=nullptr,"Allocate the UI Automation edit value");
    const auto result=edit.SetValue(raw);
    SysFreeString(raw);
    return result;
}

inline bool flag(IUIAutomationElement& element,PROPERTYID property,VARTYPE type,LONG expected) {
    VARIANT value{};
    const bool read=SUCCEEDED(element.GetCurrentPropertyValue(property,&value));
    const bool matches=read && value.vt==type && (type==VT_BOOL?value.boolVal:value.lVal)==expected;
    VariantClear(&value);
    return matches;
}

struct ContrastReplay {
    std::atomic<int> request{1},native{0},slide{0};
    static inline thread_local int current=0;
    static inline constexpr rmlui_visual::ContrastColors palettes[]={
        {0x121721,0xffed9d,0x26551a,0xffffff,0xa8a4a0},
        {0xfff8e1,0x251a0b,0x44238c,0xfffffc,0x5d5655}};
    decltype(ui::design::read_contrast_colors) previous=ui::design::read_contrast_colors;

    ContrastReplay() {current=1;ui::design::read_contrast_colors=read;}
    ~ContrastReplay() {ui::design::read_contrast_colors=previous;current=0;}
    static std::optional<rmlui_visual::ContrastColors> read() {
        return current?std::optional{palettes[current-1]}:std::nullopt;
    }
    void advance() {
        const int next=request.load();
        if(current!=next) {current=next;ui::design::state.sampled={};}
    }
    void verify_native() {
        const auto phase=current?current:3;
        if(native==phase || native==-phase)return;
        const auto exact=[](ImGuiCol slot,std::uint32_t rgb) {
            return ImGui::GetColorU32(slot)==ImGui::ColorConvertFloat4ToU32(ui::design::color(rgb));
        };
        if(!current) {
            native=exact(ImGuiCol_WindowBg,ui::design::light.bg_secondary) &&
                exact(ImGuiCol_Text,ui::design::light.text_primary)?phase:-phase;
            return;
        }
        const auto& p=palettes[current-1];
        const bool window=exact(ImGuiCol_WindowBg,p.window) && exact(ImGuiCol_Text,p.text) && exact(ImGuiCol_NavCursor,p.text);
        {ui::design::ActionStyle button(ui::design::Action::Primary);
        native=window && exact(ImGuiCol_Button,p.highlight) && exact(ImGuiCol_Text,p.highlight_text)?phase:-phase;}
    }
    void verify_slide() {
        if(!current || (slide.load()&(1<<current)) || !ImGui::GetCurrentContext()->OpenPopupStack.empty())return;
        if(const auto* window=ImGui::FindWindowByName("Slide")) {
            const auto center=window->InnerRect.GetCenter();
            const auto& io=ImGui::GetIO();
            int w,h;glfwGetFramebufferSize(glfwGetCurrentContext(),&w,&h);
            const int x=int(center.x*io.DisplayFramebufferScale.x),y=h-1-int(center.y*io.DisplayFramebufferScale.y);
            if(x<0 || x>=w || y<0 || y>=h)return;
            std::array<unsigned char,4> pixel{};
            glReadPixels(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel.data());
            if(pixel[0]==140 && pixel[1]==140 && pixel[2]==140)slide.fetch_or(1<<current);
        }
    }
};

inline void drive(std::atomic<HWND>& window,std::atomic<bool>& restored,std::atomic<bool>& request_batch,ContrastReplay& contrast) {
    const auto initialized=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    check(SUCCEEDED(initialized),"Initialize UI Automation COM client");
    struct Uninitialize {~Uninitialize(){CoUninitialize();}} uninitialize;
    wait_for([&]{return window.load()!=nullptr;},"The workbench did not create its native window");
    Client client(window.load());
    wait_for([&]{return (contrast.slide.load()&2)!=0;},"Read exact slide pixels under the first contrast palette");
    check(contrast.native==1,"Native controls must use the first contrast palette and its paired text");
    invoke(*client.expect(L"Reader (Auto)","Find the native Reader field and its current value").Get());
    const auto search=edit(*client.expect(L"Find image readers","Open the accessible reader picker",UIA_NamePropertyId,UIA_EditControlTypeId).Get());
    check(SUCCEEDED(set_value(*search.Get(),L"ppm")),"Search the reader picker through UI Automation");
    wait_for([&]{return value(*search.Get())==L"ppm";},"Read the native reader query");
    contrast.request=2;
    wait_for([&]{const auto phase=contrast.native.load();return phase==2 || phase==-2;},"Change contrast while the picker is open");
    check(contrast.native==2,"Native controls must use the second contrast palette and its paired text");
    check(value(*search.Get())==L"ppm","Changing contrast invalidated the open picker");
    invoke(*client.expect(L"PPM","Read the exact PPM choice in the open reader picker").Get());
    client.expect(L"Reader (PPM)","Read the selected native reader after closing the picker");
    wait_for([&]{return (contrast.slide.load()&4)!=0;},"Read exact slide pixels under the second contrast palette");
    const auto opener=client.expect(L"Edit image metadata","Find the metadata opener");
    invoke(*opener.Get());
    const auto original=edit(*client.expect(L"Key","Find the native metadata key").Get());
    wait_for([&]{return value(*original.Get())==L"Specimen";},"Read the original metadata key");
    const auto dialog=client.expect(L"Edit image metadata","Find the native dialog root");
    check(flag(*dialog.Get(),UIA_IsDialogPropertyId,VT_BOOL,VARIANT_TRUE) &&
        !client.find(L"host/status/jobs",UIA_AutomationIdPropertyId),"The modal must own the accessibility tree");
    invoke(*client.expect(L"Add metadata","Find Add metadata").Get());
    ComPtr<IUIAutomationValuePattern> key;
    wait_for([&] {
        if(auto field=client.find(L"Key")) {
            key=edit(*field.Get());
            return value(*key.Get()).empty();
        }
        return false;
    },"Select the exact new metadata row");
    check(FAILED(set_value(*original.Get(),L"Stale row")),"A retained edit mutated a newly selected row");
    const auto content=edit(*client.expect(L"Value","Find the editable native value field").Get());
    const std::wstring long_text(512,L'x');
    check(SUCCEEDED(set_value(*content.Get(),long_text.c_str())) && SUCCEEDED(set_value(*key.Get(),L"Specimen")),
        "Set the bounded multiline native fields");
    wait_for([&]{return value(*content.Get())==long_text && value(*key.Get())==L"Specimen";},"Read the edited draft values");
    const auto apply=client.expect(L"Apply metadata","Find the real form Apply action");
    invoke(*apply.Get());
    const auto error=client.expect(L"Duplicate metadata key. Edit or remove the duplicate before applying.","Read the real native validation error");
    check(flag(*error.Get(),UIA_LiveSettingPropertyId,VT_I4,Polite),"Validation must be a polite live region");
    check(SUCCEEDED(set_value(*key.Get(),L"Accepted key")) && SUCCEEDED(set_value(*content.Get(),L"Accessible value")),"Correct the draft through UI Automation");
    wait_for([&]{return value(*key.Get())==L"Accepted key" && value(*content.Get())==L"Accessible value";},"Read the corrected draft");
    invoke(*apply.Get());
    wait_for([&]{return !client.find(L"Duplicate metadata key. Edit or remove the duplicate before applying.");},"The corrected metadata did not clear validation");
    const auto details=client.expect(L"Description and tags","Find the native metadata form tab");
    ComPtr<IUIAutomationSelectionItemPattern> selection;
    check(SUCCEEDED(details->GetCurrentPatternAs(UIA_SelectionItemPatternId,IID_PPV_ARGS(&selection))) &&
        selection && SUCCEEDED(selection->Select()),"Select the native Details tab through UI Automation");
    const auto include=client.expect(L"Include description","Find the description checkbox in the selected tab");
    ComPtr<IUIAutomationTogglePattern> toggle;
    check(SUCCEEDED(include->GetCurrentPatternAs(UIA_TogglePatternId,IID_PPV_ARGS(&toggle))) && toggle &&
        flag(*include.Get(),UIA_ControlTypePropertyId,VT_I4,UIA_CheckBoxControlTypeId),"Publish a real Windows checkbox");
    const auto checked=[&](ToggleState expected) {ToggleState state{};return SUCCEEDED(toggle->get_CurrentToggleState(&state)) && state==expected;};
    check(checked(ToggleState_Off) && SUCCEEDED(toggle->Toggle()),"Enable the Description field via Toggle");
    wait_for([&]{return checked(ToggleState_On);},"Report the checked toggle state");
    const auto description=edit(*client.expect(L"Description","Find the newly enabled description field").Get());
    check(SUCCEEDED(set_value(*description.Get(),L"Accessible description")),"Edit the desired description");
    wait_for([&]{return value(*description.Get())==L"Accessible description";},"Read the live description");
    invoke(*client.expect(L"Apply details","Apply the current Details tab").Get());
    invoke(*client.expect(L"Cancel","Find the form close action").Get());
    wait_for([&]{return restored.load();},"Closing the dialog did not restore native focus to its opener");
    check(FAILED(set_value(*content.Get(),L"Closed draft")),"Closed dialog retained a writable control");
    request_batch=true;
    invoke(*client.expect(L"host/status/jobs","Find the workbench Jobs action",UIA_AutomationIdPropertyId).Get());
    const auto progress=client.expect(L"host/jobs/Batch analysis/progress","Find the native Batch job in Jobs",UIA_AutomationIdPropertyId);
    ComPtr<IUIAutomationRangeValuePattern> range;
    wait_for([&] {
        if(FAILED(progress->GetCurrentPatternAs(UIA_RangeValuePatternId,IID_PPV_ARGS(&range))) || !range)return false;
        double count=0;
        return SUCCEEDED(range->get_CurrentValue(&count)) && count==2;
    },"Read the completed native Batch image count");
    double minimum=-1,maximum=0;BOOL read_only=FALSE;
    check(SUCCEEDED(range->get_CurrentMinimum(&minimum)) && SUCCEEDED(range->get_CurrentMaximum(&maximum)) &&
        SUCCEEDED(range->get_CurrentIsReadOnly(&read_only)) && minimum==0 && maximum==2 && read_only &&
        FAILED(range->SetValue(0)),"Batch progress must expose its real read-only range");
    contrast.request=0;
    wait_for([&]{const auto phase=contrast.native.load();return phase==3 || phase==-3;},"Remove contrast while Jobs stays open");
    check(contrast.native==3,"Removing contrast must restore the configured Light palette");
}

inline void run(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    auto project=std::make_shared<Project>();
    for(int i=0;i<2;++i) {
        auto document=std::make_shared<Document>(Image(128,96,std::vector<std::uint8_t>(128*96*3,140)));
        document->add_rectangle({8,10,44,42},"Region");
        project->add_document(document,"Accessible slide");
    }
    const auto image=project->active_image();
    project->set_view(image,{{64,48},2,{}});
    project->set_image_metadata(image,{{"Specimen","Baseline"}});
    const auto path=directory/"accessibility.qpxproj";
    const auto layout=directory/"accessibility.ini";
    project->save_new(path.u8string());
    const auto bytes=read(path);
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx theme=light\n; qupathxx sidebar=project\n");
    ui::DesktopApplicationScope desktop(std::nullopt);
    GuiOptions options;
    options.docked_workspace=true;options.width=1440;options.height=1100;options.ui_scale=2;
    options.autosave_interval_seconds=0;
    options.layout_path=layout.u8string();
    options.project_image_path=(directory/"reader.ppm").u8string();
    options.batch_options=std::make_shared<ProjectBatchOptions>();
    options.batch_output_directory=(directory/"batch").u8string();

    std::atomic<HWND> window{nullptr};
    std::atomic<bool> restored{false},request_batch{false},finished{false};
    ContrastReplay contrast;
    auto driver=std::async(std::launch::async,[&] {
        struct Signal {std::atomic<bool>& complete;~Signal(){complete=true;}} signal{finished};
        drive(window,restored,request_batch,contrast);
    });
    workbench_action_checks::TraceScope trace;
    trace.workflow.before_frame=[&](int frame) {
        if(!frame)window=glfwGetWin32Window(glfwGetCurrentContext());
    };
    trace.commands.replay_input=[&](const auto& submit) {
        contrast.advance();
        if(request_batch.exchange(false))submit(workbench_action_checks::key(0,GuiInputKind::RunBatchKey));
    };
    ImGuiWindow* opener_window=nullptr;
    ImGuiID opener_item=0;
    trace.commands.after_frame=[&](const auto&,const auto&) {
        contrast.verify_native();
        const auto& context=*ImGui::GetCurrentContext();
        if(!opener_window && ImGui::GetTopMostPopupModal()) {
            opener_window=context.OpenPopupStack.front().RestoreNavWindow;
            if(opener_window)opener_item=opener_window->NavLastIds[ImGuiNavLayer_Main];
        }
        if(opener_window && opener_item && context.OpenPopupStack.empty() &&
                context.NavWindow==opener_window && context.NavId==opener_item)restored=true;
        if(finished)trace.commands.end_session=true;
    };
    detail::AnalysisInputsTrace framebuffer;
    framebuffer.after_render=[&]{contrast.verify_slide();};
    auto* previous_trace=std::exchange(detail::analysis_inputs_trace,&framebuffer);
    struct Reset {detail::AnalysisInputsTrace* previous;~Reset(){detail::analysis_inputs_trace=previous;}} reset{previous_trace};
    run_project_gui(project,0,{},options);
    driver.get();
    check(project->image_metadata(image)==std::map<std::string,std::string>{{"Accepted key","Accessible value"},{"Specimen","Baseline"}} &&
        project->image_description(image)=="Accessible description" && read(path)==bytes,
        "UI Automation changed the wrong metadata or wrote the saved project");
    std::cout<<"Windows UI Automation passed Reader, native tabs, checkbox, editable values, stale refusal, validation, focus return, Jobs progress, live contrast, exact RGB and saved bytes\n";
}

inline void calibration(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    auto project=std::make_shared<Project>();
    const auto slide=[] {return std::make_shared<Document>(Image(640,480,std::vector<std::uint8_t>(640*480*3,140)));};
    const auto other=slide(),document=slide();
    other->set_calibration(.75,.875);
    constexpr double initial_width=.12345678901234566;
    document->set_calibration(initial_width,.5);
    const auto revision=document->revision();
    const auto first=project->add_document(other,"Same slide"),image=project->add_document(document,"Same slide");
    project->set_active_image(image);
    project->set_view(image,{{320,240},1.5,{}});
    const auto path=directory/"calibration.qpxproj",layout=directory/"calibration.ini";
    project->save_new(path.u8string());
    const auto bytes=read(path);
    const RegionRequest sample_region{319,239,0,3,3};
    const auto raw=document->server()->read_region(sample_region).bytes();
    write(layout,"; qupathxx workspace layout v1\n; qupathxx language=en\n; qupathxx sidebar=image\n");
    ui::DesktopApplicationScope desktop(std::nullopt);
    GuiOptions options;
    options.docked_workspace=true;options.width=1440;options.height=1100;options.ui_scale=2;
    options.autosave_interval_seconds=0;options.layout_path=layout.u8string();

    std::atomic<HWND> window{nullptr};
    std::atomic<bool> field_active{false},focus_restored{false},save_requested{false},saved{false},finished{false};
    auto driver=std::async(std::launch::async,[&] {
        struct Signal {std::atomic<bool>& complete;~Signal(){complete=true;}} signal{finished};
        check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)),"Initialize calibration UI Automation client");
        struct Uninitialize {~Uninitialize(){CoUninitialize();}} uninitialize;
        wait_for([&]{return window.load()!=nullptr;},"Find the installed calibration test window");
        Client client(window.load());
        const auto opener=client.expect(L"Edit calibration","Find the accessible calibration opener",UIA_NamePropertyId,UIA_ButtonControlTypeId);
        invoke(*opener.Get(),"Open the calibration dialog through its accessible button");
        const auto width_field=client.expect(L"Pixel width (Micrometres)","Find the named calibration width and unit",UIA_NamePropertyId,UIA_EditControlTypeId);
        auto width=edit(*width_field.Get());
        auto height=edit(*client.expect(L"Pixel height (Micrometres)","Find the named calibration height and unit",UIA_NamePropertyId,UIA_EditControlTypeId).Get());
        check(value(*width.Get())==L"0.12345678901234566" && value(*height.Get())==L"0.5","The accessible drafts changed the exact original calibration");
        BOOL read_only=TRUE;
        check(SUCCEEDED(width->get_CurrentIsReadOnly(&read_only)) && !read_only && SUCCEEDED(width_field->SetFocus()),
            "The calibration width must be directly editable and focusable");
        wait_for([&]{return field_active.load();},"UI Automation focus did not activate the native width editor");
        const auto put=[&](IUIAutomationValuePattern& field,const wchar_t* text) {
            check(SUCCEEDED(set_value(field,text)),"Set the calibration draft through UI Automation");
            wait_for([&]{return value(field)==text;},"Read the exact text in the calibration draft");
        };
        const auto apply=client.expect(L"Apply calibration","Find the real calibration Apply action");
        put(*width.Get(),L"0.375e");
        invoke(*apply.Get(),"Submit the malformed calibration draft");
        const auto malformed=client.expect(L"Enter a valid pixel width.","Report incomplete numbers as a live validation error");
        check(flag(*malformed.Get(),UIA_LiveSettingPropertyId,VT_I4,Polite) && value(*width.Get())==L"0.375e",
            "Invalid input must stay in the draft for correction");
        put(*width.Get(),L"0.375");
        put(*height.Get(),L"-1");
        invoke(*apply.Get(),"Submit the nonpositive calibration draft");
        client.expect(L"calibration must be finite and positive","Read the native positive-calibration error");
        put(*height.Get(),L"+6.25e-1");
        invoke(*apply.Get(),"Apply the corrected calibration draft");
        wait_for([&]{return focus_restored.load() && client.find(L"Edit calibration",UIA_NamePropertyId,UIA_ButtonControlTypeId);},
            "Apply did not restore keyboard focus to Edit calibration");
        check(FAILED(set_value(*width.Get(),L"2")),"A closed calibration draft remained writable");
        invoke(*client.expect(L"Edit calibration","Resolve the reopened calibration button",UIA_NamePropertyId,UIA_ButtonControlTypeId).Get(),
            "Reopen calibration with the current accessibility provider");
        auto reopened_width=edit(*client.expect(L"Pixel width (Micrometres)","Reopen the width of the exact edited image").Get());
        auto reopened_height=edit(*client.expect(L"Pixel height (Micrometres)","Reopen the height of the exact edited image").Get());
        check(value(*reopened_width.Get())==L"0.375" && value(*reopened_height.Get())==L"0.625","Apply changed or exchanged the exact axis values");
        put(*reopened_width.Get(),L"7");
        invoke(*client.expect(L"Cancel","Cancel the second calibration draft").Get());
        client.expect(L"Edit calibration","Return to the workbench without applying the second draft",UIA_NamePropertyId,UIA_ButtonControlTypeId);
        check(read(path)==bytes,"Calibration Apply or Cancel saved the project without a request");
        save_requested=true;
        wait_for([&]{return saved.load();},"The explicit Save after calibration did not complete");
    });

    workbench_action_checks::TraceScope trace;
    trace.workflow.before_frame=[&](int frame) {
        if(!frame)window=glfwGetWin32Window(glfwGetCurrentContext());
    };
    bool saving=false;
    trace.commands.replay_input=[&](const auto& submit) {
        if(save_requested.exchange(false)) {
            saving=true;
            submit(workbench_action_checks::key(0,GuiInputKind::SaveKey));
        }
    };
    ImGuiWindow* opener_window=nullptr;
    ImGuiID opener_item=0;
    trace.commands.after_frame=[&](const auto&,const auto&) {
        const auto& context=*ImGui::GetCurrentContext();
        if(const auto* modal=ImGui::GetTopMostPopupModal()) {
            if(!opener_window) {
                opener_window=context.OpenPopupStack.front().RestoreNavWindow;
                if(opener_window)opener_item=opener_window->NavLastIds[ImGuiNavLayer_Main];
            }
            if(context.ActiveId==ImHashStr("##value",0,ImHashStr("Pixel width (um)",0,modal->ID)))field_active=true;
        } else if(opener_item && context.NavWindow==opener_window && context.NavId==opener_item)focus_restored=true;
        if(saving && !project->dirty() && read(path)!=bytes)saved=true;
        if(finished)trace.commands.end_session=true;
    };
    std::array<unsigned char,4> rgba{};
    detail::AnalysisInputsTrace framebuffer;
    framebuffer.after_render=[&] {
        if(!finished)return;
        const auto* viewer=ImGui::FindWindowByName("Slide");
        if(!viewer)return;
        const auto point=viewer->ClipRect.GetCenter(),scale=ImGui::GetIO().DisplayFramebufferScale;
        GLint viewport[4];glGetIntegerv(GL_VIEWPORT,viewport);
        glReadPixels(int(point.x*scale.x),viewport[3]-1-int(point.y*scale.y),1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
    };
    auto* previous_trace=std::exchange(detail::analysis_inputs_trace,&framebuffer);
    struct Reset {detail::AnalysisInputsTrace* previous;~Reset(){detail::analysis_inputs_trace=previous;}} reset{previous_trace};
    const auto report=run_project_gui(project,0,{},options);
    driver.get();
    const auto restored=Project::open_without_journal_recovery(path.u8string());
    const auto reopened=restored->document(image);
    check(report.active_image==image && report.saves_completed==1 && report.final_zoom==1.5 &&
        report.final_center.x==320 && report.final_center.y==240 && document->revision()==revision+1,
        "Calibration changed the camera or published more than the explicit valid Apply");
    check(reopened->pixel_width_um()==.375 && reopened->pixel_height_um()==.625 &&
        restored->document(first)->pixel_width_um()==.75 && restored->document(first)->pixel_height_um()==.875,
        "The saved project holds the wrong calibration or the wrong image was edited");
    check(rgba[0]==140 && rgba[1]==140 && rgba[2]==140 && reopened->server()->read_region(sample_region).bytes()==raw,
        "The calibration changed sampled slide RGB");
    std::cout<<"Windows UI Automation passed calibration opener, spoken unit names, native edit focus, live validation, stale refusal, focus return, explicit Save and reopen, camera and exact RGB\n";
}

}
#endif
