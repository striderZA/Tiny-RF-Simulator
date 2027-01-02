#pragma once

#include "group.h"
#include "imgui.h"
#include "imnodes.h"
#include "node_graph_engine.h"
#include "node_layout.h"
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ImVec2;

struct ImNodesEditorContext;

// What the widget needs to describe a hovered node in its body tooltip: the
// owning component's summary line, plus the analyzer-measured strongest-tone
// SNR of the node's first output when that measurement is available. The widget
// renders the number but never computes it — the analyzer settings live in the
// app, which owns the callback that fills this in.
struct NodeHoverInfo {
    std::string summary;
    std::optional<double> snr_dB;
    // Optional line under the SNR row that names what the SNR measures (set for PFB channels).
    std::string snr_note;
};

struct NodeGraphBounds {
    ImVec2 min;
    ImVec2 max;
};

// Outcome of a paste through the widget. On refusal `error` is non-empty and `node_ids` is empty.
struct NodeGraphPasteResult {
    std::vector<int> node_ids;
    std::string error;
};

struct NodeGraphWidgetActions {
    std::function<LinkCreationResult(int, int)> connectLink;
    std::function<bool(int)> disconnectLink;
    std::function<bool(int)> removeComponent;
    std::function<bool(int)> duplicateComponent;
    std::function<bool(int)> addProbePin;
    std::function<bool(int)> removeProbePin;
    std::function<int(std::string, std::vector<int>)> createGroup;
    std::function<bool(int)> removeGroup;
    std::function<bool(int, std::string)> renameGroup;
    std::function<bool(int, bool)> setGroupCollapsed;
    std::function<void(int)> selectGroup;
    // Align and distribute. moveNodes places the listed nodes and returns the refusal reason, or an
    // empty string when accepted.
    std::function<std::string(const std::vector<LayoutMove> &)> moveNodes;
    // Graph-wide auto-layout moves (allows collapsed-subcircuit members). Returns the refusal
    // reason, or an empty string when accepted.
    std::function<std::string(const std::vector<LayoutMove> &)> autoLayoutNodes;
    // Component clipboard through the app's clipboard owner. pasteComponents() receives the
    // grid-space top-left anchor for the pasted set; canPasteComponents() says whether there is
    // a valid copied payload to paste.
    std::function<bool(const std::vector<int> &)> copyComponents;
    std::function<NodeGraphPasteResult(LayoutPoint)> pasteComponents;
    std::function<bool()> canPasteComponents;
    // Rotates each listed component and its ports one quarter turn clockwise as one
    // undo record; returns the refusal reason, or an empty string when accepted.
    std::function<std::string(const std::vector<int> &)> rotateNodes;
    // One undo record for a multi-item canvas delete, which is not a single command.
    std::function<void(std::string)> beginEditGroup;
    std::function<bool()> endEditGroup;
};

class NodeGraphWidget {
  public:
    NodeGraphWidget(const NodeGraphEngine &engine, NodeGraphWidgetActions actions);
    ~NodeGraphWidget();

    void draw(const char *title, bool *p_open = nullptr);

    // A short-lived message painted at the canvas's bottom-left corner, e.g. the notice after a
    // removal. It lives for four seconds (ES-4) and never takes part in layout or input.
    void showNotice(std::string text, double now);
    // The notice text to show at `now`, or empty once the notice has expired.
    std::string_view noticeAt(double now) const;
    // The draw list the notice was painted into on the last draw; null when that draw painted
    // no notice, including a frame that skipped the editor (window hidden or collapsed). The
    // canvas child's list, so the notice renders above the canvas.
    const ImDrawList *noticeDrawList() const { return m_notice_draw_list; }

    std::function<void()> onNodeMoved;
    std::function<NodeHoverInfo(int graph_node_id)> onNodeHover;

    // Data-driven canvas menu: app populates from ComponentTypeRegistry.
    struct AddableComponent {
        std::string menu_label;
        std::function<void(ImVec2)> on_add;
    };
    void setAddableComponents(std::vector<AddableComponent> addable) {
        m_addable_components = std::move(addable);
    }
    const std::vector<AddableComponent> &addableComponents() const { return m_addable_components; }

    // One registered label-prefix entry: what kind a `<prefix> <id>` label is, and the
    // abbreviation the canvas title shows in place of the prefix (empty = full label).
    struct RegisteredKind {
        std::string label_prefix;
        NodeKind kind;
        std::string abbrev;
    };

    // Data-driven label-prefix → NodeKind mapping. The app feeds this from
    // ComponentTypeRegistry (label_prefix + kind + abbrev) at startup.
    void registerNodeKind(std::string label_prefix, NodeKind kind,
                          std::string abbrev = std::string()) {
        m_kind_prefixes.push_back(RegisteredKind{std::move(label_prefix), kind, std::move(abbrev)});
    }
    NodeKind kindForLabel(const std::string &label) const;
    // Compact display title for a node label: `<abbrev><suffix of the matched
    // label prefix>` (e.g. "Amplifier 103" → "AMP 103"), or the full label when
    // no registered prefix matches or the matched type has an empty abbreviation.
    std::string abbreviatedLabel(const std::string &label) const;

    // Place a node in editor-space coordinates and keep the widget's position
    // caches current. Returns true only when its stored grid origin changes.
    bool setNodeEditorSpacePosition(int node_id, ImVec2 position);
    // Makes `node_id` the only selected node, which is what the Properties panel reads. The node
    // must already be in the editor pool, as setNodeEditorSpacePosition() guarantees.
    void selectNode(int node_id);
    void placeInView(int node_id);
    // Aligns or distributes the selected nodes by their editor-space positions and sizes. A
    // selection that includes a collapsed subcircuit or its members is refused, and the refusal
    // text is left in layoutMessage() until the user dismisses the message.
    void alignSelection(AlignMode mode);
    void distributeSelection(DistributeAxis axis);
    const std::string &layoutMessage() const { return m_layout_message; }
    // Number of selection entries a layout would move: selected component nodes plus collapsed
    // blocks, with stale ImNodes entries left out. The Align and Distribute entries need two.
    int layoutSelectionCount() const;
    // Snaps the selected nodes onto the grid (ImNodes::SnapNodeToGrid), whether or not drag
    // snapping is on. The refusal rules are those of align. Nodes not yet in the pool are skipped.
    void snapSelectionToGrid();
    // Lays out every node in the graph left-to-right in topological layers (node_layout), keeping
    // the graph's current top-left corner. Collapsed-subcircuit members are laid out too, so the
    // collapsed block follows its members.
    void autoLayout();
    // Drag snapping to ImNodes' grid (TRS-80). Off by default; kept for the session only.
    void setGridSnapping(bool enabled) { m_grid_snapping = enabled; }
    bool gridSnapping() const { return m_grid_snapping; }

    // Edit commands shared by the canvas context menu and the app's Edit menu (TRS-20). Both
    // surfaces route through runCanvasEditCommand(), so their labels and effects cannot drift.
    enum class CanvasEditCommand {
        Duplicate,
        Copy,
        Paste,
        Remove,
        SelectAll,
        AlignLeft,
        AlignRight,
        AlignTop,
        AlignBottom,
        AlignCentreVertical,
        AlignCentreHorizontal,
        DistributeHorizontal,
        DistributeVertical,
        AutoLayout,
        SnapSelectionToGrid,
        Rotate90,
    };
    // Whether the command has something to act on now. `context_node_id` (>= 0) is the canvas
    // context menu's clicked node: right-clicking does not select, so Duplicate and Remove are
    // available on that node alone. Without one they mirror the canvas's Delete key: one live
    // selection entry. Select All needs a node, Align and Distribute need two, Snap Selection
    // to Grid needs one.
    bool canvasEditCommandAvailable(CanvasEditCommand command, int context_node_id = -1) const;
    // Runs the command. `context_node_id` (>= 0) is the canvas context menu's clicked node: with
    // it, Duplicate and Remove act on that node alone, exactly as the context menu always did.
    // Without it (the Edit menu and the app's key handler), they act on the live selection. Align,
    // Distribute, Snap Selection to Grid, and Select All ignore the id.
    void runCanvasEditCommand(CanvasEditCommand command, int context_node_id = -1);
    // The Align and Distribute submenus, one draw entry both surfaces use, so their labels and
    // enable rules cannot drift. `require_context_selected` is the canvas context menu's extra
    // rule: the clicked node itself must be in the selection. Call inside an open menu.
    void drawAlignSubmenu(bool require_context_selected, int context_node = -1);
    void drawDistributeSubmenu(bool require_context_selected, int context_node = -1);
    // Whether the canvas held keyboard focus on the last draw (the Delete-key gate): the app's
    // Edit-menu Delete and the Ctrl+D / Ctrl+A keys scope their edits to the focused canvas with
    // it. False while the Node Editor is hidden or unfocused.
    bool canvasFocused() const { return m_focused_last_frame; }
    // Bounds of existing component nodes and currently rendered collapsed groups in editor space,
    // excluding IDs added by the current batch. Nodes without a cached position are at the origin.
    std::optional<NodeGraphBounds>
    nodeBoundsExcluding(const std::unordered_set<int> &excluded_node_ids) const;
    ImNodesEditorContext *context() { return m_context; }
    // Last pan this widget observed (refreshed by draw(), written by setPanning()).
    // Plain data: safe to read after ImNodes::DestroyContext(), which is what the
    // exit-time viewport save does.
    ImVec2 cachedPanning() const { return m_cached_panning; }
    // Restores the persisted viewport: applies the pan through ImNodes on this
    // widget's own editor context and mirrors it into the cache, so a later
    // cachedPanning() read never needs a live ImNodes context.
    void setPanning(const ImVec2 &pan);
    void syncNodesFromEngine();
    void clearPositionCache() {
        m_properties_node = -1;
        m_last_node_editor_positions.clear();
        m_cached_node_dimensions.clear();
        m_cached_collapsed_group_bounds.clear();
        m_prev_node_grid_positions.clear();
        m_cached_grid_positions.clear();
        m_node_screen_positions.clear();
        m_registered_in_pool.clear();
        m_rendered_collapsed_groups.clear();
        m_hidden_last_frame.clear();
    }
    // Snapshots the current grid-space position of every engine node into the
    // cache. Call only while all engine nodes are registered in the imnodes pool
    // (e.g. right after a project load restores positions) so a collapsed
    // group's members keep their positions on the first frame where they are
    // hidden.
    void captureGridPositions();
    // True when the collapsed block for `group_id` was rendered this frame.
    bool collapsedGroupBlockRendered(int group_id) const {
        return m_rendered_collapsed_groups.count(group_id) > 0;
    }
    // Draw extra app-owned widgets (e.g. the graph-management bar) at the
    // top of the Node Editor window, before the node editor scope opens.
    // Empty by default; the app assigns it each frame it draws the editor.
    std::function<void()> drawAboveEditor;

    // Draw extra app-owned canvas content (the git overlay diff) after
    // EndNodeEditor, on the canvas draw list so it paints above nodes and
    // links. Receives the canvas draw list; empty by default.
    std::function<void(ImDrawList *)> drawOverlay;

    // Draw the app's parameter controls for this node inside the canvas popup.
    // Return false if the component no longer exists.
    std::function<bool(int)> drawComponentProperties;

    // Number of links drawn last frame whose two endpoints sat in different
    // collapsed groups (issue #116).
    int crossGroupLinksDrawn() const { return m_cross_group_links_drawn; }

    // Call only after each engine node already has an ImNodes pool entry, as in project restore.
    void markNodesRegistered();
    ImVec2 gridToScreenOffset() const { return m_grid_to_screen_offset; }
    // Cached editor-space position (grid plus pan) of a node's last drawn or
    // placed state; valid in headless frames. (-1, -1) marks a never-placed node.
    ImVec2 nodeEditorPosition(int node_id) const {
        auto it = m_last_node_editor_positions.find(node_id);
        return it != m_last_node_editor_positions.end() ? it->second : ImVec2(-1, -1);
    }
    // Editor-space read (grid plus pan) for agent and layout consumers. Nodes with an
    // initialized pool position are read directly; unregistered nodes and collapsed-group
    // members use the cached grid position (or the origin) plus the current pan.
    ImVec2 editorPositionForSave(int node_id);
    // Pan-independent grid position for everything stored: project save, checkpoints,
    // the git overlay, the design report, and undo records. Reads the pool's grid
    // directly (or the grid cache for unregistered/collapsed nodes) and never the pan,
    // so two saves under different pans are byte-identical.
    ImVec2 gridPositionForSave(int node_id);
    // Places a node at a grid position, applying the current pan so undo is pan-independent.
    void setNodeGridPosition(int node_id, ImVec2 grid_position);

    // Draws the schematic glyph for `kind` (and its label, if any) centred on `center`, inside the
    // shared 48x32 design box. Public so the geometry tests can measure the drawn vertices.
    static void drawSchematicSymbol(ImDrawList *dl, ImVec2 center, NodeKind kind, ImU32 color);
    // Glyph-only rotation (TRS-90): rotates the vertex range [vert_start, vert_end) — as just
    // drawn by drawSchematicSymbol — by `quarters` 90° turns about `center`. quarters is
    // normalized to 0-3; quarters == 0 changes nothing.
    static void applyGlyphRotation(ImDrawList *dl, int vert_start, int vert_end, ImVec2 center,
                                   int quarters);

    // Hand-drawn RF node chrome (node_graph/AGENTS.md, Local Contracts). Plain nodes draw these
    // on the draw list in place of ImNodes' node box, title bar and outline.
    static constexpr ImU32 kRfBodyFill = IM_COL32(18, 24, 34, 235);
    static constexpr ImU32 kRfBodyFillHovered = IM_COL32(28, 36, 50, 245);
    static constexpr ImU32 kRfSelectionCue = IM_COL32(255, 196, 64, 255);
    // The seven ImNodes colours that paint a plain node's box, title bar and outline. drawNodes
    // pushes each one as kRfNodeChromeBase before BeginNode, so ImNodes paints nothing behind the
    // RF chrome. The push and the pop both read this one list.
    static constexpr ImNodesCol kRfNodeChromeCols[] = {
        ImNodesCol_NodeBackground,
        ImNodesCol_NodeBackgroundHovered,
        ImNodesCol_NodeBackgroundSelected,
        ImNodesCol_NodeOutline,
        ImNodesCol_TitleBar,
        ImNodesCol_TitleBarHovered,
        ImNodesCol_TitleBarSelected,
    };
    static constexpr ImU32 kRfNodeChromeBase = IM_COL32(0, 0, 0, 0);
    // Filled body box with an accent border, drawn inside the node content.
    static void drawRfNodeBody(ImDrawList *dl, ImVec2 min, ImVec2 max, ImU32 accent, bool hovered);
    // Amber selection cue over the node rect and the title rule at `title_rule_y`; draws nothing
    // when the node is unselected (the body fill and inner-box stroke carry the outline).
    static void drawRfNodeFrame(ImDrawList *dl, ImVec2 min, ImVec2 max, float title_rule_y,
                                bool selected);
    // Test seam: the ImNodes colours for kRfNodeChromeCols, in that order, as the last plain node
    // saw them inside drawNodes after the transparent base push. Empty until a plain node is drawn.
    const std::vector<ImU32> &observedNodeChromeColours() const { return m_observed_node_chrome; }
    // Where drawNodes placed each connector this frame, in screen space (reset at each draw).
    // `point` is the pin anchor ImNodes hit-tests; `body_center` is the footprint centre.
    // `label` is the text drawn beside the connector after fitting to its available space;
    // `label_min`/`label_max` bound the drawn text and `font_size` is the px size it is drawn at
    // (smaller than the base font when shrunk to fit).
    struct ConnectorAnchor {
        int pin_id;
        bool input;
        ImVec2 point;
        ImVec2 body_center;
        std::string label;
        ImVec2 label_min;
        ImVec2 label_max;
        float font_size;
    };
    const std::vector<ConnectorAnchor> &observedConnectors() const { return m_observed_connectors; }
    // Screen-space rect of every node drawn this frame, with its id (reset at each draw). Test
    // seam: a placement check reads these to find a spot no other drawn node overlaps.
    struct DrawnNodeRect {
        int node_id;
        ImVec2 min;
        ImVec2 max;
    };
    const std::vector<DrawnNodeRect> &observedNodeRects() const { return m_observed_node_rects; }

  private:
    const NodeGraphEngine &m_engine;
    NodeGraphWidgetActions m_actions;
    ImNodesEditorContext *m_context;
    ImVec2 m_cached_panning{0.0f, 0.0f};
    NodeGraphBounds m_canvas_bounds{}; // Last drawn, in editor space.
    ImVec2 m_canvas_origin{};
    struct ImGuiWindow *m_canvas_window = nullptr;

    // Interaction state tracking
    int m_clicked_pin = -1;
    int m_clicked_node = -1;
    int m_context_menu_node = -1;
    int m_context_menu_link_id = -1;
    int m_properties_node = -1;
    bool m_link_created = false;
    float m_click_mouse_x = 0.0f;
    float m_click_mouse_y = 0.0f;

    void drawNodes();
    void showPinTooltips();
    void showNodeHoverTooltips();
    void showLinkTooltips();
    void drawLinks();
    void handleContextMenu(bool editor_hovered);
    void drawPropertiesPopup(bool canvas_hovered);
    void handleLinkCreation();
    void handleLinkDeletion();
    void handleNodeDeletion();
    // Undo label for one Delete press: the node's label, or the item count for several.
    std::string deletionLabel(int num_selected_links, int num_selected_nodes) const;
    // The Delete key's body: removes the selected links, then the selected nodes, opened and
    // committed as one undo record. Shared by handleNodeDeletion() and the Edit-menu Delete.
    void deleteSelection();
    void handleProbeClick();
    // Link mutation and boundary refresh are delegated to the action bundle.
    void removeLink(int link_id);

    // Subcircuit state
    std::unordered_map<int, int> m_synth_pin_to_real_pin; // rebuilt every frame
    std::unordered_map<int, int>
        m_real_to_synth_pin; // rebuilt every frame (inverse, for link drawing)

    int m_context_menu_group_id = -1;
    ImVec2 m_context_menu_pos = ImVec2(0, 0); // Editor-space position of right-click
    int m_pending_rename_group_id = -1;
    char m_rename_buffer[128] = {};

    // Rubber-band state & screen-position cache
    bool m_rubber_band_active = false;
    ImVec2 m_rubber_band_start = ImVec2(0, 0);
    ImVec2 m_rubber_band_end = ImVec2(0, 0);
    std::vector<int> m_rubber_band_members;
    std::unordered_map<int, ImVec2> m_node_screen_positions;
    // Collapsed-group members as of the last draw. ImNodes dropped them at that frame's
    // EndNodeEditor, so their positions come from the grid cache rather than from ImNodes.
    std::unordered_set<int> m_hidden_last_frame;
    // Whether the canvas held keyboard focus on the last draw (the Delete-key gate's reading);
    // cleared when the draw skips the editor or the gate refuses, so it never reads stale-true.
    bool m_focused_last_frame = false;
    ImVec2 m_grid_to_screen_offset = ImVec2(0, 0);

    // Last known grid-space (pan-independent) position of every node the
    // widget has seen rendered. Collapsed-group members stop being drawn, so
    // this cache is what lets drawGroupCollapsedBlocks() still place the block
    // (issue #116).
    std::unordered_map<int, ImVec2> m_cached_grid_positions;
    // Last measured ImNodes dimensions; hidden or not-yet-rendered nodes use a safe fallback.
    std::unordered_map<int, ImVec2> m_cached_node_dimensions;
    // Actual editor-space bounds of collapsed synthetic group nodes rendered by the widget.
    std::unordered_map<int, NodeGraphBounds> m_cached_collapsed_group_bounds;
    // Collapsed groups whose block was actually rendered this frame.
    std::unordered_set<int> m_rendered_collapsed_groups;
    // Links drawn last frame between two different collapsed groups.
    int m_cross_group_links_drawn = 0;

    // Externally readable cache of each node's editor-space position, updated
    // unconditionally every frame for every drawn node.
    std::unordered_map<int, ImVec2> m_last_node_editor_positions;
    // Baseline for detecting node moves (requires mouse release), in grid
    // space so a pan can never read as a move.
    std::unordered_map<int, ImVec2> m_prev_node_grid_positions;
    // Positions initialized by setters, project restore, or BeginNode prevent
    // syncNodesFromEngine() from resetting known positions; hidden nodes may leave the pool.
    std::unordered_set<int> m_registered_in_pool;
    std::vector<AddableComponent> m_addable_components;
    std::vector<RegisteredKind> m_kind_prefixes;
    bool m_show_create_popup = false;
    std::string m_layout_message;
    bool m_open_layout_message = false;
    // Collapsed subcircuits that had a selected member, as seen at the start of each draw. Names
    // the subcircuit when a collapse has pruned that member from the ImNodes selection.
    std::set<int> m_collapsed_selection_groups;
    // Drag snapping to the grid, applied to ImNodes' style at the start of each draw.
    bool m_grid_snapping = false;

    // The active notice (text plus the ImGui time it was shown at). Painted as draw-list text,
    // so it is never an item.
    std::string m_notice_text;
    double m_notice_shown_at = 0.0;
    // The canvas child's draw list the notice was painted into on the last draw, or null when no
    // notice was painted. Test seam: the notice must not go to the Node Editor window's own list,
    // which ImGui submits before its child windows and so is always covered by the canvas.
    ImDrawList *m_notice_draw_list = nullptr;
    std::vector<ImU32> m_observed_node_chrome;
    std::vector<ConnectorAnchor> m_observed_connectors;
    std::vector<DrawnNodeRect> m_observed_node_rects;
    void drawNotice(ImDrawList *draw_list);

    // Internal rendering helpers
    void rebuildSynthMaps();
    // Forgets ImNodes pool registrations for nodes the engine no longer has.
    void pruneMissingRegistrations();
    void drawGroupBackgrounds();
    void drawGroupCollapsedBlocks();
    void drawGroupTitleBar(const Group &g, const ImVec2 &top_left);

    // Theme & symbol drawing
    void setupDarkTheme();

    // Interaction handlers
    void detectNodeMoves();
    void handleRubberBand(bool editor_hovered);
    void handleGroupSelection();
    void runLayout(
        const std::function<std::vector<LayoutMove>(const std::vector<LayoutItem> &)> &layout);
    void showLayoutMessage(std::string message);
    std::vector<int> liveSelection(bool *has_stale) const;
    bool isLiveSelectionEntry(int id) const;
    void rememberCollapsedSelection();
    std::string layoutRefusal(const std::vector<int> &live, bool has_stale) const;
    // Graph node ids a Copy action would serialize: the context node alone (or a collapsed
    // block's members), else the live selection with collapsed blocks expanded to their members.
    std::vector<int> copyableSelection(int context_node_id) const;
    // Editor-space anchor for a paste invoked from the menu or keyboard: the pointer when it is
    // inside the canvas, else the canvas' top-left inset.
    LayoutPoint clipboardAnchorEditor() const;
    // Runs the paste action at an editor-space anchor, selects the pasted visible nodes, and
    // reports a refusal through the canvas notice.
    void pasteFromClipboard(LayoutPoint editor_anchor);
    // Measured node size from the last draw, or the safe fallback for a node not yet drawn.
    ImVec2 cachedNodeDimensions(int node_id) const;
};
