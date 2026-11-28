#pragma once

#include <imgui_internal.h>
#include <algorithm>

namespace qpx::ui {

// The Panel body remains owned by the workbench. This dock leaf reserves its
// rectangle while the native editor and sidebars undergo normal dock layout.
class EditorPanelDock {
    static constexpr auto window="##Workbench Panel reservation";
    ImGuiID id_=0;
    bool submitted_=false;

    void submit() {
        ImGui::Begin(window,nullptr,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoInputs|
            ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoFocusOnAppearing|ImGuiWindowFlags_NoNavFocus);
        ImGui::End();
        submitted_=true;
    }

public:
    ImGuiDockNode* node() const {return id_?ImGui::DockBuilderGetNode(id_):nullptr;}

    ImGuiDockNode* region(ImGuiDockNode* editor) const {
        const auto* slot=node();
        if(slot)for(auto* ancestor=editor;ancestor;ancestor=ancestor->ParentNode)
            if(ancestor==slot->ParentNode)return ancestor;
        return editor;
    }

    void forget() {
        id_=0;
        submitted_=false;
    }

    void clear() {
        if(auto* slot=node()) {
            slot->SetLocalFlags(ImGuiDockNodeFlags_None);
            ImGui::DockBuilderRemoveNode(id_);
        }
        forget();
    }

    void reserve(ImGuiDockNode* editor,float height,float available,ImGuiID root) {
        submitted_=false;
        if(!node() || region(editor)==editor) {
            clear();
            // Bind an existing window before DockSpace measures the first frame.
            submit();
            ImGui::DockBuilderSplitNode(editor->ID,ImGuiDir_Down,height/available,&id_,nullptr);
            node()->SetLocalFlags(ImGuiDockNodeFlags_NoDocking|ImGuiDockNodeFlags_NoTabBar|
                ImGuiDockNodeFlags_NoResizeY|ImGuiDockNodeFlags_NoWindowMenuButton);
            ImGui::DockBuilderDockWindow(window,id_);
            ImGui::DockBuilderFinish(root);
        }
        auto* slot=node();
        slot->SizeRef.y=height;
        slot->ParentNode->ChildNodes[0]->SizeRef.y=std::max(1.f,available-height);
    }

    void finish(ImGuiDockNode* slot) {
        if(!submitted_)submit();
        // The dock host covers the reserved area. Let the workbench receive
        // pointer input for its own splitter and Panel contents there.
        if(auto* host=ImGui::DockNodeGetRootNode(slot)->HostWindow)
            ImGui::SetWindowHitTestHole(host,slot->Pos,slot->Size);
    }
};

}
