#include "mkkit/NodeCanvas.h"

#include <imnodes.h>

#include <algorithm>
#include <cmath>

namespace mkkit {
namespace {

float unit() { return ImGui::GetFontSize() / 16.0f; }

// Pin ids for imnodes: inputs from node * 64, outputs from node * 64 + 32
constexpr int kNode = NodeCanvas::kPins * 2;
int inputId(int node, int pin) { return node * kNode + pin; }
int outputId(int node, int pin) { return node * kNode + NodeCanvas::kPins + pin; }

} // namespace

NodeCanvas::~NodeCanvas() {
    if (!m_context) return;
    ImNodes::SetCurrentContext(m_context);
    ImNodes::EditorContextFree(m_editor);
    ImNodes::DestroyContext(m_context);
}

void NodeCanvas::begin() {
    ImNodes::SetImGuiContext(ImGui::GetCurrentContext());
    if (!m_context) {
        m_context = ImNodes::CreateContext();
        ImNodes::SetCurrentContext(m_context);
        m_editor = ImNodes::EditorContextCreate();
        ImNodes::GetIO().EmulateThreeButtonMouse.Modifier = &ImGui::GetIO().KeyAlt; // Alt and a drag move the canvas
    }
    ImNodes::SetCurrentContext(m_context);
    ImNodes::EditorContextSet(m_editor);
    m_links.clear();
    ImNodes::BeginNodeEditor();
}

void NodeCanvas::place(int id, ImVec2 position) { ImNodes::SetNodeGridSpacePos(id, ImVec2(position.x * unit(), position.y * unit())); }

void NodeCanvas::node(int id, const char* title, const std::function<void()>& body) {
    m_node = id;
    ImNodes::BeginNode(id);
    ImNodes::BeginNodeTitleBar();
    ImGui::TextUnformatted(title);
    ImNodes::EndNodeTitleBar();
    body();
    ImNodes::EndNode();
    m_node = 0;
}

void NodeCanvas::input(int pin, const char* name, const std::function<void()>& beside) {
    ImNodes::BeginInputAttribute(inputId(m_node, pin));
    ImGui::TextUnformatted(name);
    if (beside) beside();
    ImNodes::EndInputAttribute();
}

void NodeCanvas::output(int pin, const char* name, float width) {
    ImNodes::BeginOutputAttribute(outputId(m_node, pin));
    const float indent = std::max(width - ImGui::CalcTextSize(name).x, 1.0f); // Indent(0) would take the style's width
    ImGui::Indent(indent);
    ImGui::TextUnformatted(name);
    ImGui::Unindent(indent);
    ImNodes::EndOutputAttribute();
}

void NodeCanvas::link(const NodeLink& link) {
    ImNodes::Link(static_cast<int>(m_links.size()), outputId(link.from, link.out), inputId(link.to, link.in));
    m_links.push_back(link);
}

NodeCanvas::Result NodeCanvas::end(const std::function<int()>& addMenu, bool keys) {
    Result done;
    if (addMenu && ImNodes::IsEditorHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("##addnode");
    if (ImGui::BeginPopup("##addnode")) {
        if (ImGui::IsWindowAppearing()) m_menuAt = ImGui::GetMousePosOnOpeningCurrentPopup();
        done.added = addMenu();
        ImGui::EndPopup();
    }
    ImNodes::MiniMap(0.15f, ImNodesMiniMapLocation_BottomRight);
    ImNodes::EndNodeEditor();
    if (done.added) ImNodes::SetNodeScreenSpacePos(done.added, m_menuAt); // after the end: this frame didn't draw it

    if (ImNodes::NumSelectedNodes() == 1) ImNodes::GetSelectedNodes(&done.picked);
    int start = 0, end = 0;
    if (ImNodes::IsLinkCreated(&start, &end)) {
        if (start % kNode < kPins) std::swap(start, end); // drawn from the input
        done.connected.push_back({start / kNode, start % kNode - kPins, end / kNode, end % kNode});
    }
    if (keys && !ImGui::GetIO().WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        std::vector<int> links(static_cast<std::size_t>(ImNodes::NumSelectedLinks()));
        if (!links.empty()) ImNodes::GetSelectedLinks(links.data());
        for (const int i : links)
            if (i >= 0 && i < static_cast<int>(m_links.size())) done.removedLinks.push_back(m_links[static_cast<std::size_t>(i)]);
        done.removedNodes.resize(static_cast<std::size_t>(ImNodes::NumSelectedNodes()));
        if (!done.removedNodes.empty()) ImNodes::GetSelectedNodes(done.removedNodes.data());
        ImNodes::ClearNodeSelection();
        ImNodes::ClearLinkSelection();
    }
    return done;
}

ImVec2 NodeCanvas::position(int id) const {
    const ImVec2 at = ImNodes::GetNodeGridSpacePos(id);
    return ImVec2(std::round(at.x / unit()), std::round(at.y / unit()));
}

} // namespace mkkit
