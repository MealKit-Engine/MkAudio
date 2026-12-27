#pragma once

// The canvas of a node graph editor over imnodes (https://github.com/Nelarius/imnodes): nodes with input and output pins, links, a menu to
// add nodes, a mini map, and what the user did as one result per frame. The graph is the app's. Library mkkit_nodes, which exists when the
// host names its imnodes sources (MKKIT_IMNODES_DIR in CMakeLists.txt).
//   m_canvas.begin();
//   for (auto& node : graph) { m_canvas.node(id, title, [&] { m_canvas.input(0, "a"); ... m_canvas.output(0, "out", width); }); }
//   m_canvas.link({from, out, to, in});
//   const mkkit::NodeCanvas::Result done = m_canvas.end(menu, focused);
#include <imgui.h>

#include <functional>
#include <vector>

struct ImNodesContext;
struct ImNodesEditorContext;

namespace mkkit {

struct NodeLink {
    int from = 0, out = 0; // node and its output pin
    int to = 0, in = 0;    // node and its input pin
    bool operator==(const NodeLink&) const = default;
};

class NodeCanvas {
public:
    static constexpr int kPins = 32; // most pins on one side of a node

    NodeCanvas() = default;
    ~NodeCanvas();
    NodeCanvas(const NodeCanvas&) = delete;
    NodeCanvas& operator=(const NodeCanvas&) = delete;

    // Fills the rest of the current window. Node ids are above 0
    void begin();
    // Where the node is, in units of 1/16 of the font size, so a graph looks the same at any scale. Set it when the graph was loaded or stepped
    void place(int id, ImVec2 position);
    void node(int id, const char* title, const std::function<void()>& body);
    // Inside a node's body. beside: what follows the pin's name (a number for a pin that isn't connected)
    void input(int pin, const char* name, const std::function<void()>& beside = {});
    void output(int pin, const char* name, float width); // at the right edge of a body this wide
    void link(const NodeLink& link);

    struct Result {
        std::vector<NodeLink> connected;    // a link that was drawn; its input may have had another one
        std::vector<NodeLink> removedLinks; // Delete or Backspace
        std::vector<int> removedNodes;      // with it: their links are the app's to remove
        int added = 0;                      // what addMenu returned; it was placed where the menu opened
        int picked = 0;                     // the one selected node, 0: none or several
    };
    // addMenu: the items of the right-click menu, returns the id of a node it added, else 0. keys: Delete removes the selection
    Result end(const std::function<int()>& addMenu, bool keys);
    ImVec2 position(int id) const; // after end(), rounded

private:
    ImNodesContext* m_context = nullptr;
    ImNodesEditorContext* m_editor = nullptr;
    int m_node = 0;
    ImVec2 m_menuAt{};
    std::vector<NodeLink> m_links; // of this frame, by link id
};

} // namespace mkkit
