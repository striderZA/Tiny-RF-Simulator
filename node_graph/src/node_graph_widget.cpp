#define IMGUI_DEFINE_MATH_OPERATORS
#include "node_graph_widget.h"
#include "imgui.h"
#include "imgui_internal.h" // ShadeVertsTransformPos (TRS-90 glyph rotation)
#include "imnodes.h"
#include "logging_core.h"
#include "ui_tokens.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

NodeGraphWidget::NodeGraphWidget(const NodeGraphEngine &engine, NodeGraphWidgetActions actions)
    : m_engine(engine), m_actions(std::move(actions)), m_context(nullptr) {
    m_context = ImNodes::EditorContextCreate();
    ImNodes::EditorContextSet(m_context);
    // Seed the cache from the fresh context so exit-time saves are correct even
    // before the first draw.
    m_cached_panning = ImNodes::EditorContextGetPanning();
}

NodeGraphWidget::~NodeGraphWidget() { ImNodes::EditorContextFree(m_context); }

bool NodeGraphWidget::setNodeEditorSpacePosition(int node_id, ImVec2 position) {
    ImNodes::EditorContextSet(m_context);
    const ImVec2 pan = ImNodes::EditorContextGetPanning();
    const ImVec2 desired_grid = position - pan;
    const bool registered = m_registered_in_pool.count(node_id) != 0;
    const bool hidden = m_hidden_last_frame.count(node_id) != 0;

    ImVec2 current_grid(0.0f, 0.0f);
    const auto cached_grid = m_cached_grid_positions.find(node_id);
    if (registered && !hidden)
        current_grid = ImNodes::GetNodeGridSpacePos(node_id);
    else if (cached_grid != m_cached_grid_positions.end())
        current_grid = cached_grid->second;

    const auto same_coordinate = [](float current, float desired, float canvas_pan,
                                    float editor_position) {
        if (current == desired)
            return true;
        if (!std::isfinite(current) || !std::isfinite(desired) || !std::isfinite(canvas_pan) ||
            !std::isfinite(editor_position))
            return false;
        const float scale = std::max({1.0f, std::abs(canvas_pan), std::abs(editor_position)});
        return std::abs(current - desired) <= std::numeric_limits<float>::epsilon() * scale;
    };
    const bool unchanged = same_coordinate(current_grid.x, desired_grid.x, pan.x, position.x) &&
                           same_coordinate(current_grid.y, desired_grid.y, pan.y, position.y);
    const bool needs_registration = !registered && !hidden;
    if (unchanged && !needs_registration) {
        if (registered && !hidden)
            m_cached_grid_positions[node_id] = current_grid;
        return false;
    }

    // Also register a new node whose desired position is already the origin.
    ImNodes::SetNodeEditorSpacePos(node_id, position);
    m_registered_in_pool.insert(node_id);
    m_last_node_editor_positions[node_id] = ImNodes::GetNodeEditorSpacePos(node_id);
    const ImVec2 grid_position = ImNodes::GetNodeGridSpacePos(node_id);
    m_prev_node_grid_positions[node_id] = grid_position;
    m_cached_grid_positions[node_id] = grid_position;
    return !unchanged;
}

void NodeGraphWidget::selectNode(int node_id) {
    ImNodes::EditorContextSet(m_context);
    ImNodes::ClearNodeSelection();
    ImNodes::SelectNode(node_id);
}

void NodeGraphWidget::placeInView(int node_id) {
    constexpr ImVec2 footprint{128.0f, 128.0f};
    constexpr ImVec2 padding{12.0f, 12.0f};
    const ImVec2 start = m_canvas_bounds.min + padding;
    const ImVec2 end = m_canvas_bounds.max - footprint;
    const ImRect canvas(m_canvas_bounds.min, m_canvas_bounds.max);
    std::vector<ImRect> blocked;
    if (m_canvas_window) {
        auto *canvas_root = m_canvas_window->RootWindowDockTree;
        for (ImGuiWindow *window : GImGui->Windows) {
            // Only independently stacked windows cover the canvas. Ignore transient tooltips;
            // docked content is clipped to its own pane, and hidden tabs paint nothing.
            if (window->RootWindowDockTree != window || window == canvas_root || window->Hidden ||
                !(window->Active || window->WasActive) ||
                (window->Flags & ImGuiWindowFlags_Tooltip) ||
                !ImGui::IsWindowAbove(window, canvas_root))
                continue;
            ImRect bounds = window->OuterRectClipped;
            bounds.Translate(-m_canvas_origin);
            if (bounds.Overlaps(canvas)) {
                bounds.Expand(padding);
                blocked.push_back(bounds);
            }
        }
    }
    const auto window_count = blocked.size();
    for (const auto &node : m_engine.nodes()) {
        if (node.node_id != node_id && !m_hidden_last_frame.count(node.node_id)) {
            const ImVec2 pos = editorPositionForSave(node.node_id);
            const ImRect bounds(pos, pos + cachedNodeDimensions(node.node_id) + padding);
            if (bounds.Overlaps(canvas))
                blocked.push_back(bounds);
        }
    }
    for (const auto &[group_id, bounds] : m_cached_collapsed_group_bounds) {
        const ImRect rect(bounds.min, bounds.max);
        if (m_rendered_collapsed_groups.count(group_id) && rect.Overlaps(canvas))
            blocked.push_back(rect);
    }

    const auto find_slot = [&](std::size_t count) -> std::optional<ImVec2> {
        // A fit can start at the inset or at the trailing edge of an obstruction.
        float y = start.y;
        while (y <= end.y) {
            float x = start.x;
            while (x <= end.x) {
                float next_x = x;
                const ImRect candidate(ImVec2(x, y), ImVec2(x, y) + footprint);
                for (std::size_t i = 0; i < count; ++i)
                    if (blocked[i].Overlaps(candidate))
                        next_x = std::max(next_x, blocked[i].Max.x);
                if (next_x == x)
                    return ImVec2(x, y);
                x = next_x;
            }
            float next_y = std::numeric_limits<float>::infinity();
            for (std::size_t i = 0; i < count; ++i)
                if (blocked[i].Max.y > y)
                    next_y = std::min(next_y, blocked[i].Max.y);
            y = next_y;
        }
        return std::nullopt;
    };
    auto slot = find_slot(blocked.size());
    // On a packed canvas, overlap another node rather than hide behind a window.
    if (!slot && blocked.size() != window_count)
        slot = find_slot(window_count);
    setNodeEditorSpacePosition(node_id, slot.value_or(canvas.Min));
}

ImVec2 NodeGraphWidget::cachedNodeDimensions(int node_id) const {
    const ImVec2 kFallbackNodeDimensions(260.0f, 160.0f);
    const auto it = m_cached_node_dimensions.find(node_id);
    return it != m_cached_node_dimensions.end() ? it->second : kFallbackNodeDimensions;
}

std::optional<NodeGraphBounds>
NodeGraphWidget::nodeBoundsExcluding(const std::unordered_set<int> &excluded_node_ids) const {
    std::optional<NodeGraphBounds> bounds;
    const auto include_bounds = [&bounds](const NodeGraphBounds &candidate) {
        if (!bounds) {
            bounds = candidate;
            return;
        }
        bounds->min.x = std::min(bounds->min.x, candidate.min.x);
        bounds->min.y = std::min(bounds->min.y, candidate.min.y);
        bounds->max.x = std::max(bounds->max.x, candidate.max.x);
        bounds->max.y = std::max(bounds->max.y, candidate.max.y);
    };

    for (const auto &node : m_engine.nodes()) {
        if (excluded_node_ids.count(node.node_id))
            continue;

        const auto position_it = m_last_node_editor_positions.find(node.node_id);
        const ImVec2 position = position_it != m_last_node_editor_positions.end()
                                    ? position_it->second
                                    : ImVec2(0.0f, 0.0f);
        const ImVec2 dimensions = cachedNodeDimensions(node.node_id);
        include_bounds({position, position + dimensions});
    }

    for (const auto &group : m_engine.groups()) {
        if (!group.collapsed || !m_rendered_collapsed_groups.count(group.id))
            continue;
        const auto bounds_it = m_cached_collapsed_group_bounds.find(group.id);
        if (bounds_it != m_cached_collapsed_group_bounds.end())
            include_bounds(bounds_it->second);
    }
    return bounds;
}

void NodeGraphWidget::syncNodesFromEngine() {
    ImNodes::EditorContextSet(m_context);
    for (const auto &node : m_engine.nodes()) {
        // Register node with the imnodes pool if not already present.
        // SetNodeGridSpacePos uses ObjectPoolFindOrCreateObject internally,
        // so it creates the node if it doesn't exist. To avoid resetting
        // positions of already-registered nodes, we only call it the first
        // time we see a given node ID.
        if (m_registered_in_pool.insert(node.node_id).second) {
            ImNodes::SetNodeGridSpacePos(node.node_id, ImVec2(0, 0));
            const ImVec2 grid_position = ImNodes::GetNodeGridSpacePos(node.node_id);
            m_cached_grid_positions[node.node_id] = grid_position;
            m_last_node_editor_positions[node.node_id] =
                ImNodes::GetNodeEditorSpacePos(node.node_id);
            m_prev_node_grid_positions[node.node_id] = grid_position;
        }
    }
}

void NodeGraphWidget::captureGridPositions() {
    ImNodes::EditorContextSet(m_context);
    m_cached_grid_positions.clear();
    for (const auto &node : m_engine.nodes()) {
        const ImVec2 grid_position = ImNodes::GetNodeGridSpacePos(node.node_id);
        m_cached_grid_positions[node.node_id] = grid_position;
        m_last_node_editor_positions[node.node_id] = ImNodes::GetNodeEditorSpacePos(node.node_id);
        m_prev_node_grid_positions[node.node_id] = grid_position;
    }
}

void NodeGraphWidget::markNodesRegistered() {
    for (const auto &node : m_engine.nodes()) {
        m_registered_in_pool.insert(node.node_id);
    }
}

void NodeGraphWidget::pruneMissingRegistrations() {
    for (auto it = m_registered_in_pool.begin(); it != m_registered_in_pool.end();) {
        const int node_id = *it;
        const bool present =
            std::any_of(m_engine.nodes().begin(), m_engine.nodes().end(),
                        [node_id](const GraphNode &node) { return node.node_id == node_id; });
        if (present)
            ++it;
        else
            it = m_registered_in_pool.erase(it);
    }
}

ImVec2 NodeGraphWidget::editorPositionForSave(int node_id) {
    ImNodes::EditorContextSet(m_context);
    if (!m_registered_in_pool.count(node_id) || m_hidden_last_frame.count(node_id)) {
        // New GUI-created nodes may not have reached BeginNode yet. Collapsed-group members
        // are also absent from the pool. Use the last known grid position, or origin for a
        // never-placed node, then apply the current pan to produce editor-space coordinates.
        const auto grid_it = m_cached_grid_positions.find(node_id);
        const ImVec2 grid =
            grid_it != m_cached_grid_positions.end() ? grid_it->second : ImVec2(0, 0);
        return grid + ImNodes::EditorContextGetPanning();
    }
    return ImNodes::GetNodeEditorSpacePos(node_id);
}

ImVec2 NodeGraphWidget::gridPositionForSave(int node_id) {
    ImNodes::EditorContextSet(m_context);
    if (!m_registered_in_pool.count(node_id) || m_hidden_last_frame.count(node_id)) {
        // Same gate as editorPositionForSave(): unregistered nodes and
        // collapsed-group members read the pan-independent grid cache, so the
        // stored value never round-trips through the pan.
        const auto grid_it = m_cached_grid_positions.find(node_id);
        return grid_it != m_cached_grid_positions.end() ? grid_it->second : ImVec2(0, 0);
    }
    return ImNodes::GetNodeGridSpacePos(node_id);
}

void NodeGraphWidget::setNodeGridPosition(int node_id, ImVec2 grid_position) {
    ImNodes::EditorContextSet(m_context);
    const ImVec2 pan = ImNodes::EditorContextGetPanning();
    setNodeEditorSpacePosition(node_id, ImVec2(grid_position.x + pan.x, grid_position.y + pan.y));
}

void NodeGraphWidget::setPanning(const ImVec2 &pan) {
    ImNodes::EditorContextSet(m_context);
    ImNodes::EditorContextResetPanning(pan);
    m_cached_panning = pan;
}

void NodeGraphWidget::showNotice(std::string text, double now) {
    m_notice_text = std::move(text);
    m_notice_shown_at = now;
}

std::string_view NodeGraphWidget::noticeAt(double now) const {
    // Shown while now - shown_at < 4.0 (ES-4); the clock is monotonic, so a notice cannot
    // expire before it was shown.
    constexpr double kNoticeLifetime = 4.0;
    if (m_notice_text.empty() || now - m_notice_shown_at >= kNoticeLifetime)
        return {};
    return m_notice_text;
}

void NodeGraphWidget::drawNotice(ImDrawList *draw_list) {
    m_notice_draw_list = nullptr;
    const std::string_view text = noticeAt(ImGui::GetTime());
    if (text.empty() || draw_list == nullptr)
        return;
    // Draw-list only: the notice must not take part in layout or input.
    const ImGuiStyle &style = ImGui::GetStyle();
    const ImVec2 text_size = ImGui::CalcTextSize(text.data(), text.data() + text.size());
    const ImVec2 window_pos = ImGui::GetWindowPos();
    const ImVec2 window_size = ImGui::GetWindowSize();
    const ImVec2 text_pos(window_pos.x + style.WindowPadding.x,
                          window_pos.y + window_size.y - style.WindowPadding.y - text_size.y);
    const ImVec2 rect_min(text_pos.x - style.FramePadding.x, text_pos.y - style.FramePadding.y);
    const ImVec2 rect_max(text_pos.x + text_size.x + style.FramePadding.x,
                          window_pos.y + window_size.y - style.WindowPadding.y);
    draw_list->AddRectFilled(rect_min, rect_max, ImGui::GetColorU32(ImGuiCol_PopupBg),
                             style.PopupRounding);
    draw_list->AddText(text_pos, ImGui::GetColorU32(ImGuiCol_Text), text.data(),
                       text.data() + text.size());
    m_notice_draw_list = draw_list;
}

void NodeGraphWidget::draw(const char *title, bool *p_open) {
    // Cleared before Begin: a frame that skips the editor (hidden or collapsed) paints no
    // notice, and noticeDrawList() must not report the previous frame's list.
    m_notice_draw_list = nullptr;
    m_focused_last_frame = false;
    ImNodes::EditorContextSet(m_context);

    if (ImGui::Begin(title, p_open)) {
        m_focused_last_frame = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows |
                                                      ImGuiFocusedFlags_NoPopupHierarchy);
        setupDarkTheme();
        rebuildSynthMaps();
        rememberCollapsedSelection();

        drawGroupBackgrounds();

        if (drawAboveEditor)
            drawAboveEditor();

        ImNodes::BeginNodeEditor();
        // ImNodes hosts the canvas in a child window. ImGui submits a window's own draw list
        // before its children's, so the notice must go to the canvas list or the canvas covers it.
        ImDrawList *const canvas_draw_list = ImGui::GetWindowDrawList();
        m_canvas_window = ImGui::GetCurrentWindow();
        m_canvas_origin = ImGui::GetCursorScreenPos();
        m_canvas_bounds = {canvas_draw_list->GetClipRectMin() - m_canvas_origin,
                           canvas_draw_list->GetClipRectMax() - m_canvas_origin};

        drawNodes();
        drawGroupCollapsedBlocks();
        drawLinks();

        // Cache editor hover state before EndNodeEditor (IsEditorHovered only works inside scope)
        bool editor_hovered = ImNodes::IsEditorHovered();
        const bool canvas_hovered = editor_hovered && ImGui::IsWindowHovered();

        ImNodes::EndNodeEditor();

        // Mirror the live pan into the cache: the exit-time viewport save reads
        // it after src/main.cpp may have destroyed the ImNodes context, and the
        // pan can only change inside the editor scope that just closed.
        m_cached_panning = ImNodes::EditorContextGetPanning();

        // Registrations outlive ImNodes' pool: a removed node stops being drawn, and ImNodes
        // prunes it at EndNodeEditor. Drop those ids so a later position write (undo restoring
        // the node) never reads a pool entry that is gone.
        pruneMissingRegistrations();

        // The undo/removal notice sits on the canvas, after the editor closes its scope and on the
        // canvas's own draw list so it paints above the grid and nodes.
        drawNotice(canvas_draw_list);

        if (drawOverlay)
            drawOverlay(canvas_draw_list);

        // Rubber-band selection (Shift+drag on empty space)
        handleRubberBand(editor_hovered);

        // Hover tooltips (after EndNodeEditor per imnodes query pattern)
        showPinTooltips();
        showNodeHoverTooltips();
        showLinkTooltips();

        // Process interactions after EndNodeEditor (IsNodeHovered requires scope None)
        handleLinkCreation();
        handleLinkDeletion();
        handleProbeClick();
        handleGroupSelection();
        handleContextMenu(editor_hovered);
        handleNodeDeletion();
        detectNodeMoves();

        // "Create Subcircuit" popup after rubber-band selection
        if (m_show_create_popup) {
            if (ImGui::BeginPopupModal("CreateSubcircuit", nullptr,
                                       ImGuiWindowFlags_AlwaysAutoResize)) {
                static char name_buf[128];
                static int last_member_count = -1;
                if (last_member_count != static_cast<int>(m_rubber_band_members.size())) {
                    std::snprintf(name_buf, sizeof(name_buf), "Subcircuit %d",
                                  m_engine.numGroups() + 1);
                    last_member_count = static_cast<int>(m_rubber_band_members.size());
                }

                ImGui::Text("Members (%zu):", m_rubber_band_members.size());
                ImGui::Indent();
                for (int nid : m_rubber_band_members) {
                    for (const auto &n : m_engine.nodes()) {
                        if (n.node_id == nid) {
                            ImGui::TextUnformatted(n.label.c_str());
                            break;
                        }
                    }
                }
                ImGui::Unindent();

                ImGui::InputText("Name", name_buf, sizeof(name_buf));

                if (ImGui::Button("Create")) {
                    if (m_actions.createGroup)
                        m_actions.createGroup(name_buf, m_rubber_band_members);
                    m_show_create_popup = false;
                    last_member_count = -1;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) {
                    m_show_create_popup = false;
                    last_member_count = -1;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }
        // pop the 9 imnodes + 1 ImGui color styles pushed by setupDarkTheme() at frame start.
        // ponytail: explicit pop rather than relying on imnodes' frame-level reset,
        // which does NOT auto-pop user-pushed color styles.
        ImNodes::PopColorStyle(); // PinHovered
        ImNodes::PopColorStyle(); // Pin
        ImNodes::PopColorStyle(); // TitleBar
        ImNodes::PopColorStyle(); // NodeOutline
        ImNodes::PopColorStyle(); // NodeBackground
        ImNodes::PopColorStyle(); // Link
        ImNodes::PopColorStyle(); // GridLinePrimary
        ImNodes::PopColorStyle(); // GridLine
        ImNodes::PopColorStyle(); // GridBackground
        ImGui::PopStyleColor();   // WindowBg
        if (drawComponentProperties)
            drawPropertiesPopup(canvas_hovered);
    }
    ImGui::End();
}

void NodeGraphWidget::drawPropertiesPopup(bool canvas_hovered) {
    constexpr const char *popup = "Component Properties";
    const auto find_node = [this](int id) {
        return std::ranges::find(m_observed_node_rects, id, &DrawnNodeRect::node_id);
    };
    // Use the actual canvas clip, not the enclosing editor window or graph bar.
    ImRect bounds(m_canvas_bounds.min + m_canvas_origin, m_canvas_bounds.max + m_canvas_origin);
    const ImGuiViewport &viewport = *ImGui::GetWindowViewport();
    bounds.ClipWith(ImRect(viewport.WorkPos, viewport.WorkPos + viewport.WorkSize));
    const bool has_room = bounds.GetWidth() > 0.0f && bounds.GetHeight() > 0.0f;
    const ImGuiIO &io = ImGui::GetIO();
    if (has_room && (canvas_hovered || m_focused_last_frame) && io.KeyMods == 0 &&
        !io.WantTextInput && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
        ImGui::IsKeyPressed(ImGuiKey_E, false)) {
        int target = -1;
        if (!canvas_hovered || !ImNodes::IsNodeHovered(&target) ||
            find_node(target) == m_observed_node_rects.end()) {
            target = -1;
            if (m_focused_last_frame && ImNodes::NumSelectedNodes() == 1 &&
                ImNodes::NumSelectedLinks() == 0)
                ImNodes::GetSelectedNodes(&target);
        }
        if (find_node(target) != m_observed_node_rects.end()) {
            m_properties_node = target;
            ImGui::OpenPopup(popup);
        }
    }

    if (!ImGui::IsPopupOpen(popup)) {
        m_properties_node = -1;
        return;
    }

    const auto node = find_node(m_properties_node);
    if (has_room && node != m_observed_node_rects.end()) {
        const float em = ImGui::GetFontSize();
        const float width = std::min(26.0f * em, bounds.GetWidth());
        const float right = node->max.x + em * 0.5f;
        const float left = node->min.x - em * 0.5f - width;
        const float x = right + width <= bounds.Max.x ? right : left;
        // Use the node's vertical fraction as the pivot: auto-height content stays within
        // the bounds at both edges, including when a control expands or collapses.
        const float fraction =
            std::clamp((node->min.y - bounds.Min.y) / bounds.GetHeight(), 0.0f, 1.0f);
        ImGui::SetNextWindowPos(ImVec2(std::clamp(x, bounds.Min.x, bounds.Max.x - width),
                                       bounds.Min.y + fraction * bounds.GetHeight()),
                                ImGuiCond_Always, ImVec2(0.0f, fraction));
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(width, 0.0f), ImVec2(width, std::min(28.0f * em, bounds.GetHeight())));
    }

    if (ImGui::BeginPopup(popup)) {
        if (!has_room || node == m_observed_node_rects.end() ||
            !drawComponentProperties(m_properties_node))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

namespace {

// The registered entry whose label prefix matches `label` with the longest
// prefix, or nullptr. Longest matching prefix wins, so an overlapping pair such
// as "SPDT Switch" / "SPDT Switch (2:1)" cannot depend on registration order.
const NodeGraphWidget::RegisteredKind *
longestPrefixMatch(const std::vector<NodeGraphWidget::RegisteredKind> &kinds,
                   const std::string &label) {
    const NodeGraphWidget::RegisteredKind *best = nullptr;
    for (const auto &entry : kinds) {
        if (label.rfind(entry.label_prefix, 0) != 0)
            continue;
        if (!best || entry.label_prefix.size() > best->label_prefix.size())
            best = &entry;
    }
    return best;
}

} // namespace

NodeKind NodeGraphWidget::kindForLabel(const std::string &label) const {
    const auto *match = longestPrefixMatch(m_kind_prefixes, label);
    return match ? match->kind : NodeKind::Unknown;
}

std::string NodeGraphWidget::abbreviatedLabel(const std::string &label) const {
    const auto *match = longestPrefixMatch(m_kind_prefixes, label);
    if (!match || match->abbrev.empty())
        return label;
    return match->abbrev + label.substr(match->label_prefix.size());
}

namespace {

// Measure using the current atlas size; smaller connector labels scale those same glyphs.
float textWidth(std::string_view text, float size) {
    const float base_size = ImGui::GetFontSize();
    const char *end = text.data() + text.size();
    return ImGui::GetFont()->CalcTextSizeA(base_size, FLT_MAX, 0.0f, text.data(), end).x *
           (size / base_size);
}

// Trims `text` with a trailing "..." so it fits `max_width` at `size` px; unchanged when it already
// fits. Cuts only at UTF-8 character starts, so a multi-byte character is never split.
std::string fitTextToWidth(const std::string &text, float max_width, float size) {
    if (textWidth(text, size) <= max_width)
        return text;
    constexpr std::string_view ellipsis = "...";
    std::string candidate;
    for (size_t keep = text.size(); keep-- > 0;) {
        if ((static_cast<unsigned char>(text[keep]) & 0xC0) == 0x80)
            continue; // continuation byte, not a cut point
        candidate.assign(text, 0, keep);
        candidate += ellipsis;
        if (textWidth(candidate, size) <= max_width)
            return candidate;
    }
    return std::string(ellipsis);
}

// Label for pin `index`, or `fallback` when the node sets no label for it.
std::string_view pinLabel(const std::vector<std::string> &labels, size_t index,
                          std::string_view fallback) {
    if (index < labels.size() && !labels[index].empty())
        return labels[index];
    return fallback;
}

// Corner rounding for the RF body and the node frame.
constexpr float kBodyRounding = 4.0f;
constexpr float kFrameRounding = 6.0f;

// `color` with its alpha byte replaced (IM_COL32 keeps alpha in the top byte).
ImU32 withAlpha(ImU32 color, unsigned alpha) { return (color & 0x00FFFFFFu) | (alpha << 24); }

// Connector geometry (node_graph/AGENTS.md, Local Contracts). The glyph is a ring drawn over each
// transparent pin. Labels sit inside the body, in the strip between the body edge and the 48 px
// symbol box, which is 24 px wide on each side of a 96 px body.
constexpr float kConnectorRadius = 4.0f;
// Opaque fill inside each ring, so the link ends under the ring. It is not kRfBodyFill, which is
// translucent (alpha 235): a translucent ring would let the lead line show through.
constexpr ImU32 kConnectorFill = IM_COL32(18, 24, 34, 255);
constexpr float kSymbolBoxHalfW = 24.0f;
constexpr float kConnectorLabelInset = 2.0f;
// Widest a connector label may be before it is elided: the full strip, less the inset. Any label
// that fits is drawn in full; only a label wider than the strip is trimmed with "...".
constexpr float kConnectorLabelMaxW = kSymbolBoxHalfW - kConnectorLabelInset;

// Canonical symbol box extents (48x32 design box centred on the body). Horizontal-side labels sit
// in the strip between the body edge and this box.
constexpr float kSymbolBoxW = 2.0f * kSymbolBoxHalfW;
constexpr float kSymbolBoxH = 32.0f;
// Gap kept between neighbouring labels on one side, and the smallest scale a label shrinks to
// before it is trimmed with "...".
constexpr float kLabelGap = 2.0f;
constexpr float kMinLabelScale = 0.75f;

// Canonical (unrotated) RF body in px. A footprint rotated by an odd number of quarters is
// kCanonicalBodyH wide and kCanonicalBodyW tall (node_graph/AGENTS.md, Footprint rotation).
constexpr float kCanonicalBodyW = 96.0f;
constexpr float kCanonicalBodyH = 64.0f;
// Footprint sides, clockwise on screen from the top. A footprint rotated by q quarters moves
// each canonical side q places clockwise.
constexpr int kSideTop = 0;
constexpr int kSideRight = 1;
constexpr int kSideLeft = 3;

// Rotates a body-centred screen offset by `quarters` clockwise 90-degree steps (y down).
ImVec2 rotateQuarters(ImVec2 v, int quarters) {
    switch (quarters & 3) {
    case 1:
        return ImVec2(-v.y, v.x);
    case 2:
        return ImVec2(-v.x, -v.y);
    case 3:
        return ImVec2(v.y, -v.x);
    default:
        return v;
    }
}

// Where one connector sits on the footprint: the pin anchor (where ImNodes hit-tests, links
// attach, and the glyph is drawn), the point where its lead meets the body, and the side it lands
// on.
struct ConnectorPlacement {
    ImVec2 point;
    ImVec2 body_edge;
    int side;
};

// One connector: its pin, direction, index on its side, the slot length along that side, and
// placement.
struct PinSpot {
    int pin_id;
    bool input;
    size_t index;
    float slot;
    ConnectorPlacement place;
};

// Appends the placements of one side's pins. Inputs are on the canonical left side and outputs
// on the right. Each pin takes an equal slot along its side; the anchor stands `pad` (the ImNodes
// node padding) outside the body edge. Rotation moves the whole side, so pins follow the footprint.
void placeConnectorSide(const std::vector<int> &pins, bool input, ImVec2 centre, float pad,
                        int quarters, std::vector<PinSpot> &out) {
    if (pins.empty())
        return;
    const float n = static_cast<float>(pins.size());
    const float edge_x = input ? -kCanonicalBodyW * 0.5f : kCanonicalBodyW * 0.5f;
    const float anchor_x = edge_x + (input ? -pad : pad);
    const int canonical_side = input ? kSideLeft : kSideRight;
    for (size_t k = 0; k < pins.size(); ++k) {
        const float dy =
            (static_cast<float>(k) + 0.5f) * kCanonicalBodyH / n - kCanonicalBodyH * 0.5f;
        out.push_back({pins[k],
                       input,
                       k,
                       kCanonicalBodyH / n,
                       {centre + rotateQuarters(ImVec2(anchor_x, dy), quarters),
                        centre + rotateQuarters(ImVec2(edge_x, dy), quarters),
                        (canonical_side + quarters) & 3}});
    }
}

// One side's connector attributes: zero-width, one per pin, stacked as tall as the canonical body.
// Pins are transparent; their anchors are set after EndNode and the glyph is drawn there.
void layoutConnectorSide(const std::vector<int> &pins, bool input) {
    if (pins.empty())
        return;
    const float slot = kCanonicalBodyH / static_cast<float>(pins.size());
    // Zero vertical spacing keeps the slots exactly body height in total.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    ImGui::BeginGroup();
    for (size_t k = 0; k < pins.size(); ++k) {
        ImNodes::PushColorStyle(ImNodesCol_Pin, NodeGraphWidget::kRfNodeChromeBase);
        ImNodes::PushColorStyle(ImNodesCol_PinHovered, NodeGraphWidget::kRfNodeChromeBase);
        if (input)
            ImNodes::BeginInputAttribute(pins[k]);
        else
            ImNodes::BeginOutputAttribute(pins[k]);
        ImGui::Dummy(ImVec2(0.0f, slot));
        if (input)
            ImNodes::EndInputAttribute();
        else
            ImNodes::EndOutputAttribute();
        ImNodes::PopColorStyle();
        ImNodes::PopColorStyle();
    }
    ImGui::EndGroup();
    ImGui::PopStyleVar();
}
} // namespace

void NodeGraphWidget::drawRfNodeBody(ImDrawList *dl, ImVec2 min, ImVec2 max, ImU32 accent,
                                     bool hovered) {
    dl->AddRectFilled(min, max, hovered ? kRfBodyFillHovered : kRfBodyFill, kBodyRounding);
    // Hover emphasis lives here on the body (brightened fill plus a slightly thicker inner-box
    // stroke); the outer node frame draws nothing when unselected.
    dl->AddRect(min, max, withAlpha(accent, hovered ? 255u : 170u), kBodyRounding, 0,
                hovered ? 1.5f : 1.0f);
}

void NodeGraphWidget::drawRfNodeFrame(ImDrawList *dl, ImVec2 min, ImVec2 max, float title_rule_y,
                                      bool selected) {
    // No outer frame when unselected: the body fill and its inner-box stroke carry the node
    // outline and hover emphasis. Only the selection cue strokes the node rect.
    if (!selected)
        return;
    // Amber cue: a 2 px outline with a faint halo just outside it, and the amber title rule.
    const ImVec2 pad(3.0f, 3.0f);
    dl->AddRect(min - pad, max + pad, withAlpha(kRfSelectionCue, 80), kFrameRounding + 3.0f, 0,
                3.0f);
    dl->AddRect(min, max, kRfSelectionCue, kFrameRounding, 0, 2.0f);
    dl->AddLine(ImVec2(min.x + 1.0f, title_rule_y), ImVec2(max.x - 1.0f, title_rule_y),
                kRfSelectionCue, 1.0f);
}

void NodeGraphWidget::drawNodes() {
    // Clear screen position cache - will be repopulated for nodes drawn this frame.
    // This ensures detectNodeMoves() only checks nodes that were actually drawn,
    // not stale entries from previous frames.
    m_node_screen_positions.clear();
    m_observed_connectors.clear();
    m_observed_node_rects.clear();
    const std::unordered_set<int> previously_hidden = m_hidden_last_frame;
    std::unordered_set<int> hidden_nodes;
    for (const auto &g : m_engine.groups()) {
        if (g.collapsed) {
            for (int nid : g.member_node_ids)
                hidden_nodes.insert(nid);
        }
    }
    m_hidden_last_frame = hidden_nodes;

    bool first_visible = true;
    for (const auto &node : m_engine.nodes()) {
        if (hidden_nodes.count(node.node_id))
            continue;

        const bool was_hidden = previously_hidden.count(node.node_id) > 0;
        if (was_hidden) {
            // ImNodes drops hidden members at EndNodeEditor. Restore the cached grid position
            // before their first BeginNode after expansion.
            const auto cached_position = m_cached_grid_positions.find(node.node_id);
            if (cached_position != m_cached_grid_positions.end())
                ImNodes::SetNodeGridSpacePos(node.node_id, cached_position->second);
        }

        const NodeKind kind = kindForLabel(node.label);
        const ImU32 color = static_cast<ImU32>(themeColor(kind));
        // ImNodes copies its node chrome colours at BeginNode, so push the transparent base first.
        for (ImNodesCol col : NodeGraphWidget::kRfNodeChromeCols)
            ImNodes::PushColorStyle(col, NodeGraphWidget::kRfNodeChromeBase);
        // Test seam: what ImNodes now holds for each chrome colour, read back from its style.
        m_observed_node_chrome.clear();
        for (ImNodesCol col : NodeGraphWidget::kRfNodeChromeCols)
            m_observed_node_chrome.push_back(ImNodes::GetStyle().Colors[col]);
        ImNodes::BeginNode(node.node_id);
        m_registered_in_pool.insert(node.node_id);
        // A cache restore is not a user drag; reset both movement baselines.
        if (was_hidden) {
            m_last_node_editor_positions[node.node_id] =
                ImNodes::GetNodeEditorSpacePos(node.node_id);
            m_prev_node_grid_positions[node.node_id] = ImNodes::GetNodeGridSpacePos(node.node_id);
        }

        // Cache screen-space positions after BeginNode registers the node in the imnodes
        // pool, so GetNodeScreenSpacePos/GetNodeGridSpacePos don't assert on first frame.
        // drawGroupBackgrounds and drawGroupCollapsedBlocks use this cache because hidden
        // nodes get removed from the pool by ObjectPoolUpdate in EndNodeEditor.
        ImVec2 screen_pos = ImNodes::GetNodeScreenSpacePos(node.node_id);
        m_node_screen_positions[node.node_id] = screen_pos;
        // Remember the pan-independent grid position too. Collapsed-group
        // members stop being drawn (and are dropped from the imnodes pool), so
        // this cache is what lets drawGroupCollapsedBlocks() place their block
        // (issue #116).
        ImVec2 grid_pos = ImNodes::GetNodeGridSpacePos(node.node_id);
        m_cached_grid_positions[node.node_id] = grid_pos;
        if (first_visible) {
            // Refresh the grid-to-screen offset from the first visible node every frame
            // so it's always current with panning changes.
            m_grid_to_screen_offset = screen_pos - grid_pos;
            first_visible = false;
        }
        // The body is a fixed 96x64 box. The title is clamped to its width, so a long label
        // cannot widen the node past the body plus node padding.
        constexpr float BODY_W = 96.0f;
        constexpr float BODY_H = 64.0f;
        const bool selected = ImNodes::IsNodeSelected(node.node_id);
        ImNodes::BeginNodeTitleBar();
        // Display the type's abbreviation where the label's registered prefix sat ("Amplifier
        // 103" → "AMP 103"); the full label falls back when no prefix matches or the type has
        // no abbreviation. The stored label never changes — display only.
        // Footprint (TRS-90 whole-component rotation): odd quarters swap the canonical body's
        // width and height. The title is clamped to the footprint width.
        const int footprint_q = normalizeRotationQuarters(node.footprint_rotation_quarters);
        const float foot_w = (footprint_q & 1) ? BODY_H : BODY_W;
        const float foot_h = (footprint_q & 1) ? BODY_W : BODY_H;
        const std::string title =
            fitTextToWidth(abbreviatedLabel(node.label), foot_w, ImGui::GetFontSize());
        if (selected)
            ImGui::PushStyleColor(ImGuiCol_Text, NodeGraphWidget::kRfSelectionCue);
        ImGui::TextUnformatted(title.c_str());
        if (selected)
            ImGui::PopStyleColor();
        ImNodes::EndNodeTitleBar();

        // Keep top-edge connectors clear of the horizontal title.
        if (footprint_q & 1)
            ImGui::Dummy(ImVec2(0.0f, ImNodes::GetStyle().NodePadding.x + kConnectorRadius));

        // Body origin: the cursor is the footprint's top-left once the title bar is placed. The
        // connector columns are zero-width, so the body starts at the same point.
        const ImVec2 body_origin = ImGui::GetCursorScreenPos();
        const ImVec2 body_center(body_origin.x + foot_w * 0.5f, body_origin.y + foot_h * 0.5f);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 body_max = body_origin + ImVec2(foot_w, foot_h);
        drawRfNodeBody(dl, body_origin, body_max, color,
                       ImGui::IsMouseHoveringRect(body_origin, body_max));
        // Glyph-only rotation (TRS-90): rotate the just-drawn symbol's vertices about the body
        // centre; the footprint, pins, and chrome do not follow this field.
        const int quarters = normalizeRotationQuarters(node.rotation_quarters);
        const int vert_start = dl->VtxBuffer.Size;
        drawSchematicSymbol(dl, body_center, kind, color);
        if (quarters != 0)
            applyGlyphRotation(dl, vert_start, dl->VtxBuffer.Size, body_center, quarters);

        // Body row: input connectors | footprint | output connectors. The columns are zero-width
        // attributes; ImNodes' flow position is not the pin anchor, which is set after EndNode.
        layoutConnectorSide(node.input_pin_ids, true);
        if (!node.input_pin_ids.empty())
            ImGui::SameLine(0.0f, 0.0f);
        ImGui::Dummy(ImVec2(foot_w, foot_h));
        if (!node.output_pin_ids.empty())
            ImGui::SameLine(0.0f, 0.0f);
        layoutConnectorSide(node.output_pin_ids, false);

        ImNodes::EndNode();
        for (size_t i = 0; i < std::size(NodeGraphWidget::kRfNodeChromeCols); ++i)
            ImNodes::PopColorStyle();
        // Frame after EndNode, when the node rect is measured. Draws nothing unless selected,
        // when the amber cue and its title rule go down.
        const ImVec2 node_min = ImNodes::GetNodeScreenSpacePos(node.node_id);
        const ImVec2 node_max = node_min + ImNodes::GetNodeDimensions(node.node_id);
        m_observed_node_rects.push_back({node.node_id, node_min, node_max});
        drawRfNodeFrame(ImGui::GetWindowDrawList(), node_min, node_max,
                        body_origin.y - ImGui::GetStyle().ItemSpacing.y * 0.5f, selected);

        // Part number drawn on the draw list below the body, centred on it. It adds no row
        // inside BeginNode, so a library part's node height no longer grows by one text line;
        // the clamp keeps it from widening the node.
        if (!node.part_number.empty()) {
            const std::string part = fitTextToWidth(node.part_number, foot_w, ImGui::GetFontSize());
            const float part_w = textWidth(part, ImGui::GetFontSize());
            dl->AddText(
                ImVec2(body_origin.x + (foot_w - part_w) * 0.5f,
                       body_max.y + ((footprint_q & 1) ? ImNodes::GetStyle().NodePadding.x +
                                                             kConnectorRadius + 2.0f
                                                       : ImGui::GetStyle().ItemSpacing.y * 0.5f)),
                ImGui::GetColorU32(ImGuiCol_TextDisabled), part.c_str());
        }

        // Pin anchors and connector glyphs, after EndNode when the node rect is measured. Each
        // anchor is set on its pin before EndNodeEditor, so ImNodes' hover, link creation, and link
        // drawing use the same point the glyph is drawn at.

        const float pad = ImNodes::GetStyle().NodePadding.x;
        std::vector<PinSpot> pin_spots;
        placeConnectorSide(node.input_pin_ids, true, body_center, pad, footprint_q, pin_spots);
        placeConnectorSide(node.output_pin_ids, false, body_center, pad, footprint_q, pin_spots);
        for (const PinSpot &spot : pin_spots) {
            const ImVec2 direction =
                rotateQuarters(ImVec2(spot.input ? -1.0f : 1.0f, 0.0f), footprint_q);
            ImNodes::SetPinAnchor(spot.pin_id, spot.place.point, direction, body_origin, body_max);
        }

        const ImU32 label_color = ImGui::GetColorU32(ImGuiCol_Text);
        ImFont *font = ImGui::GetFont();
        const float base_size = ImGui::GetFontSize();
        const bool rotated_quarter = (footprint_q & 1) != 0;
        // Labels on a horizontal side sit in the strip between the body edge and the symbol box.
        const float strip = rotated_quarter ? (kCanonicalBodyW - kSymbolBoxW) * 0.5f
                                            : (kCanonicalBodyH - kSymbolBoxH) * 0.5f;
        auto rawLabel = [&](const PinSpot &spot) {
            return spot.input ? pinLabel(node.input_labels, spot.index, "IN")
                              : pinLabel(node.output_labels, spot.index, "OUT");
        };
        auto labelMaxW = [&](const PinSpot &spot) {
            const bool vertical_side =
                spot.place.side == kSideLeft || spot.place.side == kSideRight;
            return vertical_side ? kConnectorLabelMaxW : spot.slot - kLabelGap;
        };
        // Labels on one side share one size, the largest every label there fits: a vertical side's
        // labels must stack within the slot pitch, a horizontal side's within the strip, and
        // widths shrink toward kMinLabelScale before trimming. Pin anchors never depend on this.
        std::array<float, 4> side_size;
        side_size.fill(base_size);
        for (const PinSpot &spot : pin_spots) {
            const bool vertical_side =
                spot.place.side == kSideLeft || spot.place.side == kSideRight;
            const float height_fit =
                vertical_side ? spot.slot - kLabelGap : strip - kConnectorLabelInset;
            const float max_w = labelMaxW(spot);
            const float full_w = textWidth(rawLabel(spot), base_size);
            float fit = height_fit;
            if (full_w > max_w) {
                // Shrink toward the floor, but never so far that even the "..." trim overflows.
                const float ellipsis_w = textWidth("...", base_size);
                const float shrink =
                    std::max(base_size * max_w / full_w, base_size * kMinLabelScale);
                fit = std::min(fit, std::min(shrink, base_size * max_w / ellipsis_w));
            }
            float &side = side_size[spot.place.side];
            side = std::min(side, fit);
        }
        for (const PinSpot &spot : pin_spots) {
            const ConnectorPlacement &place = spot.place;
            const int color_slot = m_engine.probeColorSlotForPin(spot.pin_id);
            const ImU32 glyph =
                color_slot >= 0 ? rgbToImU32(spectrum_probe_slots::kColorsRgb[color_slot]) : color;
            dl->AddLine(place.point, place.body_edge, glyph, 1.5f);
            dl->AddCircleFilled(place.point, kConnectorRadius, kConnectorFill, 16);
            dl->AddCircle(place.point, kConnectorRadius, glyph, 16, 1.5f);
            const float size = side_size[place.side];
            const std::string text =
                fitTextToWidth(std::string(rawLabel(spot)), labelMaxW(spot), size);
            const float text_w = textWidth(text, size);
            ImVec2 text_pos;
            if (place.side == kSideLeft)
                text_pos =
                    ImVec2(body_origin.x + kConnectorLabelInset, place.point.y - size * 0.5f);
            else if (place.side == kSideRight)
                text_pos =
                    ImVec2(body_max.x - kConnectorLabelInset - text_w, place.point.y - size * 0.5f);
            else if (place.side == kSideTop)
                text_pos =
                    ImVec2(place.point.x - text_w * 0.5f, body_origin.y + kConnectorLabelInset);
            else
                text_pos =
                    ImVec2(place.point.x - text_w * 0.5f, body_max.y - kConnectorLabelInset - size);
            const int text_start = dl->VtxBuffer.Size;
            dl->AddText(font, base_size, text_pos, label_color, text.c_str());
            if (size != base_size) {
                const float scale = size / base_size;
                for (int i = text_start; i < dl->VtxBuffer.Size; ++i)
                    dl->VtxBuffer[i].pos = text_pos + (dl->VtxBuffer[i].pos - text_pos) * scale;
            }
            const ImVec2 label_max(text_pos.x + text_w, text_pos.y + size);
            m_observed_connectors.push_back({spot.pin_id, spot.input, place.point, body_center,
                                             text, text_pos, label_max, size});
        }
        m_cached_node_dimensions[node.node_id] = ImNodes::GetNodeDimensions(node.node_id);
    }
}

void NodeGraphWidget::drawLinks() {
    m_cross_group_links_drawn = 0;
    std::unordered_set<int> hidden_nodes;
    for (const auto &g : m_engine.groups()) {
        if (g.collapsed) {
            for (int nid : g.member_node_ids)
                hidden_nodes.insert(nid);
        }
    }

    auto pin_owner_node = [this](int pin_id) -> int {
        for (const auto &n : m_engine.nodes()) {
            for (int p : n.input_pin_ids)
                if (p == pin_id)
                    return n.node_id;
            for (int p : n.output_pin_ids)
                if (p == pin_id)
                    return n.node_id;
        }
        return -1;
    };

    for (const auto &link : m_engine.links()) {
        int start_node = pin_owner_node(link.start_pin_id);
        int end_node = pin_owner_node(link.end_pin_id);
        if (start_node < 0 || end_node < 0)
            continue;

        bool start_hidden = hidden_nodes.count(start_node) > 0;
        bool end_hidden = hidden_nodes.count(end_node) > 0;
        if (start_hidden && end_hidden &&
            m_engine.groupIdForNode(start_node) == m_engine.groupIdForNode(end_node)) {
            continue; // both endpoints inside the same collapsed group
        }

        // When a link endpoint is on a hidden (grouped) node, redirect the link to the
        // group's synthesized boundary pin so it visually attaches to the collapsed block.
        // See spec: "links that exit the group are drawn from the boundary pin (collapsed)
        // or from the internal pin (expanded)".
        int draw_start_pin = link.start_pin_id;
        int draw_end_pin = link.end_pin_id;
        if (start_hidden) {
            auto it = m_real_to_synth_pin.find(link.start_pin_id);
            if (it != m_real_to_synth_pin.end()) {
                draw_start_pin = it->second;
            } else {
                continue; // no boundary pin for this internal pin; skip
            }
        }
        if (end_hidden) {
            auto it = m_real_to_synth_pin.find(link.end_pin_id);
            if (it != m_real_to_synth_pin.end()) {
                draw_end_pin = it->second;
            } else {
                continue;
            }
        }

        if (start_hidden && end_hidden)
            ++m_cross_group_links_drawn;
        ImNodes::Link(link.link_id, draw_start_pin, draw_end_pin);
    }
}

void NodeGraphWidget::handleContextMenu(bool editor_hovered) {
    bool right_click = ImGui::IsMouseReleased(ImGuiMouseButton_Right);

    if (right_click && editor_hovered) {
        int hovered_node = -1;
        bool node_hovered = ImNodes::IsNodeHovered(&hovered_node);

        if (node_hovered) {
            if (hovered_node >= 50000 && hovered_node < 100000) {
                ImGui::OpenPopup("group_context_menu");
                m_context_menu_group_id = hovered_node;
            } else {
                ImGui::OpenPopup("node_context_menu");
                m_context_menu_node = hovered_node;
            }
        } else if (ImNodes::IsLinkHovered(&m_context_menu_link_id)) {
            ImGui::OpenPopup("link_context_menu");
        } else {
            // Capture mouse position in editor space for component placement
            ImVec2 mouse_screen = ImGui::GetMousePos();
            ImVec2 window_pos = ImGui::GetWindowPos();
            m_context_menu_pos =
                ImVec2(mouse_screen.x - window_pos.x, mouse_screen.y - window_pos.y);
            ImGui::OpenPopup("canvas_context_menu");
        }
    }

    // Render popups unconditionally so they stay open across frames
    if (ImGui::BeginPopup("group_context_menu")) {
        const Group *g = m_engine.groupById(m_context_menu_group_id);
        if (g) {
            if (ImGui::MenuItem(g->collapsed ? "Expand" : "Collapse")) {
                if (m_actions.setGroupCollapsed)
                    m_actions.setGroupCollapsed(m_context_menu_group_id, !g->collapsed);
            }
            if (ImGui::MenuItem("Rename")) {
                m_pending_rename_group_id = m_context_menu_group_id;
                std::strncpy(m_rename_buffer, g->name.c_str(), sizeof(m_rename_buffer) - 1);
                m_rename_buffer[sizeof(m_rename_buffer) - 1] = '\0';
                ImGui::OpenPopup("RenameSubcircuit");
            }
            if (ImGui::MenuItem("Copy")) {
                if (m_actions.copyComponents && !g->member_node_ids.empty())
                    (void)m_actions.copyComponents(g->member_node_ids);
            }
            if (ImGui::MenuItem("Ungroup")) {
                if (m_actions.removeGroup)
                    m_actions.removeGroup(m_context_menu_group_id);
            }
        }
        ImGui::EndPopup();
    }
    if (m_pending_rename_group_id >= 0 &&
        ImGui::BeginPopupModal("RenameSubcircuit", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!m_engine.groupById(m_pending_rename_group_id)) {
            m_pending_rename_group_id = -1;
            ImGui::CloseCurrentPopup();
        } else {
            ImGui::InputText("Name", m_rename_buffer, sizeof(m_rename_buffer));
            if (ImGui::Button("Rename")) {
                if (m_actions.renameGroup)
                    m_actions.renameGroup(m_pending_rename_group_id, m_rename_buffer);
                m_pending_rename_group_id = -1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                m_pending_rename_group_id = -1;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("node_context_menu")) {
        // Same dispatch the app's Edit menu uses (TRS-20), so the two surfaces stay in sync.
        const auto edit_item = [this](const char *label, CanvasEditCommand command,
                                      int context_node) {
            if (ImGui::MenuItem(label, nullptr, false,
                                canvasEditCommandAvailable(command, context_node)))
                runCanvasEditCommand(command, context_node);
        };
        edit_item("Duplicate", CanvasEditCommand::Duplicate, m_context_menu_node);
        edit_item("Copy", CanvasEditCommand::Copy, m_context_menu_node);
        edit_item("Rotate 90°", CanvasEditCommand::Rotate90, m_context_menu_node);
        edit_item("Remove", CanvasEditCommand::Remove, m_context_menu_node);
        ImGui::Separator();
        drawAlignSubmenu(true, m_context_menu_node);
        drawDistributeSubmenu(true, m_context_menu_node);
        edit_item("Auto Layout", CanvasEditCommand::AutoLayout, m_context_menu_node);
        const bool can_snap =
            layoutSelectionCount() >= 1 && ImNodes::IsNodeSelected(m_context_menu_node);
        if (ImGui::MenuItem("Snap selection to grid", nullptr, false, can_snap))
            snapSelectionToGrid();
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("link_context_menu")) {
        if (ImGui::MenuItem("Remove"))
            removeLink(m_context_menu_link_id);
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("canvas_context_menu")) {
        for (const auto &addable : m_addable_components) {
            if (ImGui::MenuItem(addable.menu_label.c_str())) {
                if (addable.on_add)
                    addable.on_add(m_context_menu_pos);
            }
        }
        if (!m_addable_components.empty())
            ImGui::Separator();
        const bool can_paste = m_actions.canPasteComponents && m_actions.canPasteComponents();
        if (ImGui::MenuItem("Paste", nullptr, false, can_paste))
            pasteFromClipboard(LayoutPoint{m_context_menu_pos.x, m_context_menu_pos.y});
        if (ImGui::MenuItem("Auto Layout", nullptr, false,
                            canvasEditCommandAvailable(CanvasEditCommand::AutoLayout)))
            autoLayout();
        ImGui::EndPopup();
    }
    // Opened here, outside the popup scopes above, so the modal shares the window's ID stack.
    if (m_open_layout_message) {
        ImGui::OpenPopup("LayoutRefused");
        m_open_layout_message = false;
    }
    if (ImGui::BeginPopupModal("LayoutRefused", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(m_layout_message.c_str());
        if (ImGui::Button("OK")) {
            m_layout_message.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void NodeGraphWidget::handleLinkCreation() {
    int start_pin, end_pin;
    m_link_created = ImNodes::IsLinkCreated(&start_pin, &end_pin);
    if (m_link_created) {
        // Translate synthesized boundary pin ids to real internal pin ids
        if (start_pin >= 100000) {
            auto it = m_synth_pin_to_real_pin.find(start_pin);
            if (it != m_synth_pin_to_real_pin.end())
                start_pin = it->second;
        }
        if (end_pin >= 100000) {
            auto it = m_synth_pin_to_real_pin.find(end_pin);
            if (it != m_synth_pin_to_real_pin.end())
                end_pin = it->second;
        }
        if (start_pin < 100000 && end_pin < 100000 && m_actions.connectLink) {
            const LinkCreationResult result = m_actions.connectLink(start_pin, end_pin);
            switch (result.refusal_reason) {
            case LinkRefusalReason::InputOccupied:
                showNotice("Input already connected", ImGui::GetTime());
                break;
            case LinkRefusalReason::Cycle:
                showNotice("Connection would create a cycle", ImGui::GetTime());
                break;
            case LinkRefusalReason::InvalidPins:
                showNotice("Connection refused: invalid pins", ImGui::GetTime());
                break;
            case LinkRefusalReason::IncompatiblePorts:
                showNotice("Connection refused: incompatible ports", ImGui::GetTime());
                break;
            case LinkRefusalReason::None:
                break;
            }
        }
    }
}

void NodeGraphWidget::handleLinkDeletion() {
    int link_id;
    if (ImNodes::IsLinkDestroyed(&link_id))
        removeLink(link_id);
}

void NodeGraphWidget::removeLink(int link_id) {
    if (m_actions.disconnectLink)
        m_actions.disconnectLink(link_id);
}

void NodeGraphWidget::handleNodeDeletion() {
    // Delete belongs to the focused canvas only: another window's selection, a popup hosted
    // by the canvas (CreateSubcircuit/RenameSubcircuit), and a text field's editing keys (as
    // in the Properties panel) must not remove graph nodes. NoPopupHierarchy keeps a focused
    // canvas popup from counting as the Node Editor, because that popup is not the canvas.
    // The query reads the Node Editor because this runs inside its own Begin/End.
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows |
                                ImGuiFocusedFlags_NoPopupHierarchy) ||
        ImGui::GetIO().WantTextInput)
        return;
    if (ImGui::IsKeyPressed(ImGuiKey_Delete))
        deleteSelection();
}

void NodeGraphWidget::deleteSelection() {
    // Called from the Edit menu and the key handler too, where the current editor context is not
    // the canvas's: the selection queries below must read this canvas.
    ImNodes::EditorContextSet(m_context);
    // The removals below are individual commands, so the whole Delete is opened as one undo
    // record; the guard closes it on every exit, including a throw from a callback.
    const int num_selected_links = ImNodes::NumSelectedLinks();
    const int num_selected = ImNodes::NumSelectedNodes();
    struct EditGroupCloser {
        const NodeGraphWidgetActions &actions;
        bool opened;
        ~EditGroupCloser() {
            if (!opened || !actions.endEditGroup)
                return;
            // A throw out of a destructor terminates the process, so the commit is guarded.
            // A throw from capture() or diffSnapshots leaves the history's baseline
            // un-advanced, so the delete's changes are absorbed into the next committed
            // record; only a throw after the baseline advanced (in the push) loses them.
            try {
                actions.endEditGroup();
            } catch (const std::exception &error) {
                LOG_ERROR("Canvas delete: the edit record was not committed: %s", error.what());
            } catch (...) {
                LOG_ERROR("Canvas delete: the edit record was not committed");
            }
        }
    } closer{m_actions, false};
    if (num_selected_links + num_selected > 0 && m_actions.beginEditGroup) {
        m_actions.beginEditGroup(deletionLabel(num_selected_links, num_selected));
        closer.opened = true;
    }

    // Deleting selected links takes priority over nodes (imnodes clears the
    // other selection on click, but both may be selected programmatically).
    if (num_selected_links > 0) {
        std::vector<int> selected_links(num_selected_links);
        ImNodes::GetSelectedLinks(selected_links.data());
        for (int link_id : selected_links)
            removeLink(link_id);
        ImNodes::ClearLinkSelection();
    }

    if (num_selected > 0) {
        std::vector<int> selected_nodes(num_selected);
        ImNodes::GetSelectedNodes(selected_nodes.data());
        for (int node_id : selected_nodes) {
            if (m_actions.removeComponent)
                m_actions.removeComponent(node_id);
            // Remove from position caches so they don't accumulate stale entries
            m_node_screen_positions.erase(node_id);
            m_cached_grid_positions.erase(node_id);
            m_last_node_editor_positions.erase(node_id);
            m_prev_node_grid_positions.erase(node_id);
        }
        ImNodes::ClearNodeSelection();
    }
}

std::string NodeGraphWidget::deletionLabel(int num_selected_links, int num_selected_nodes) const {
    const int total = num_selected_links + num_selected_nodes;
    if (total == 1 && num_selected_nodes == 1) {
        int node_id = -1;
        ImNodes::GetSelectedNodes(&node_id);
        for (const GraphNode &node : m_engine.nodes()) {
            if (node.node_id == node_id)
                return "Remove " + node.label;
        }
    }
    return "Remove " + std::to_string(total) + (total == 1 ? " item" : " items");
}

void NodeGraphWidget::handleProbeClick() {
    int hovered_pin = -1;
    int hovered_node = -1;

    // Detect click start on a pin or node
    if (ImGui::IsMouseClicked(0)) {
        ImVec2 pos = ImGui::GetMousePos();
        m_click_mouse_x = pos.x;
        m_click_mouse_y = pos.y;

        if (ImNodes::IsPinHovered(&hovered_pin)) {
            m_clicked_pin = hovered_pin;
        } else if (ImNodes::IsNodeHovered(&hovered_node)) {
            m_clicked_node = hovered_node;
        }
    }

    // On mouse release, if no link was created
    bool ctrl = ImGui::GetIO().KeyCtrl;
    bool shift = ImGui::GetIO().KeyShift;
    if (ImGui::IsMouseReleased(0) && (ctrl || shift)) {
        ImVec2 release_pos = ImGui::GetMousePos();
        float dx = release_pos.x - m_click_mouse_x;
        float dy = release_pos.y - m_click_mouse_y;
        bool is_click = std::sqrt(dx * dx + dy * dy) < 5.0f && !m_link_created;

        if (is_click) {
            int target_pin = -1;
            if (m_clicked_pin >= 0) {
                target_pin = m_clicked_pin;
            } else if (m_clicked_node >= 0) {
                for (const auto &node : m_engine.nodes()) {
                    if (node.node_id == m_clicked_node && !node.output_pin_ids.empty()) {
                        target_pin = node.output_pin_ids[0];
                        break;
                    }
                }
            }
            if (target_pin < 0 && m_clicked_node >= 50000 && m_clicked_node < 100000) {
                // Group-block click; probe the first output boundary pin — the same
                // pin the collapsed block's tooltip hint is gated on.
                target_pin = m_engine.firstOutputBoundaryPin(m_clicked_node);
            }
            if (target_pin >= 100000) {
                // Synthesized boundary pin id; translate to real internal pin id
                auto it = m_synth_pin_to_real_pin.find(target_pin);
                if (it != m_synth_pin_to_real_pin.end()) {
                    target_pin = it->second;
                } else {
                    target_pin = -1; // stale pin id
                }
            }
            if (target_pin >= 0) {
                if (ctrl) {
                    if (m_actions.addProbePin)
                        m_actions.addProbePin(target_pin);
                } else if (shift && m_actions.removeProbePin) {
                    m_actions.removeProbePin(target_pin);
                }
            }
        }

        m_clicked_pin = -1;
        m_clicked_node = -1;
        m_link_created = false;
        return;
    }

    // Non-ctrl click: just reset state (no probe action, imnodes handles selection)
    if (ImGui::IsMouseReleased(0) || ImGui::IsMouseReleased(1)) {
        m_clicked_pin = -1;
        m_clicked_node = -1;
        m_link_created = false;
    }
}

void NodeGraphWidget::setupDarkTheme() {
    // ImNodes reads its snap flag while dragging, so the toggle is applied on every draw.
    ImNodesStyle &style = ImNodes::GetStyle();
    if (m_grid_snapping)
        style.Flags |= ImNodesStyleFlags_GridSnapping;
    else
        style.Flags &= ~ImNodesStyleFlags_GridSnapping;
    // ponytail: pushes are popped at the end of the same draw() call (balanced
    // before the closing ImGui::End()). Per-node title/border overrides are
    // pushed inside BeginNode/EndNode and explicitly popped in the same block.
    ImGui::PushStyleColor(ImGuiCol_WindowBg,
                          rgbToImU32(ui_tokens::kCanvasEditorBg)); // editor window
    ImNodes::PushColorStyle(ImNodesCol_GridBackground, rgbToImU32(ui_tokens::kCanvasGridBg));
    ImNodes::PushColorStyle(ImNodesCol_GridLine,
                            withAlpha(rgbToImU32(ui_tokens::kCanvasGridLine), 100));
    ImNodes::PushColorStyle(ImNodesCol_GridLinePrimary,
                            withAlpha(rgbToImU32(ui_tokens::kCanvasGridLinePrimary), 120));
    ImNodes::PushColorStyle(ImNodesCol_Link, withAlpha(rgbToImU32(ui_tokens::kCanvasLink), 200));
    ImNodes::PushColorStyle(ImNodesCol_NodeBackground, rgbToImU32(ui_tokens::kCanvasNodeBg));
    ImNodes::PushColorStyle(ImNodesCol_NodeOutline, rgbToImU32(ui_tokens::kCanvasNodeOutline));
    ImNodes::PushColorStyle(ImNodesCol_TitleBar, rgbToImU32(ui_tokens::kCanvasTitleBar));
    ImNodes::PushColorStyle(ImNodesCol_Pin, rgbToImU32(ui_tokens::kCanvasPin));
    ImNodes::PushColorStyle(ImNodesCol_PinHovered, rgbToImU32(ui_tokens::kCanvasPinHovered));
}

// Edit commands shared by the canvas context menu and the app's Edit menu (TRS-20). The context
// menu's own labels and enable rules below route through the same dispatch, so the two surfaces
// cannot drift.
bool NodeGraphWidget::canvasEditCommandAvailable(CanvasEditCommand command,
                                                 int context_node_id) const {
    // Called from the app's Edit menu too, where the current editor context is not the canvas's.
    ImNodes::EditorContextSet(m_context);
    switch (command) {
    case CanvasEditCommand::Duplicate:
    case CanvasEditCommand::Remove:
        // Without a context node the command acts on the live selection, like the canvas's
        // Delete key: one live entry is enough.
        return context_node_id >= 0 || layoutSelectionCount() >= 1;
    case CanvasEditCommand::Copy:
        // A context node alone, else the live selection; a collapsed block contributes its
        // members, so any live selection entry can be copied.
        return context_node_id >= 0 || layoutSelectionCount() >= 1;
    case CanvasEditCommand::Paste:
        return m_actions.canPasteComponents && m_actions.canPasteComponents();
    case CanvasEditCommand::SelectAll:
        return !m_engine.nodes().empty();
    case CanvasEditCommand::AlignLeft:
    case CanvasEditCommand::AlignRight:
    case CanvasEditCommand::AlignTop:
    case CanvasEditCommand::AlignBottom:
    case CanvasEditCommand::AlignCentreVertical:
    case CanvasEditCommand::AlignCentreHorizontal:
    case CanvasEditCommand::DistributeHorizontal:
    case CanvasEditCommand::DistributeVertical:
        // Layout acts on the selection, so it needs two or more selected nodes.
        return layoutSelectionCount() >= 2;
    case CanvasEditCommand::AutoLayout:
        return m_engine.nodes().size() >= 2;
    case CanvasEditCommand::SnapSelectionToGrid:
        return layoutSelectionCount() >= 1;
    case CanvasEditCommand::Rotate90:
        // Same enable rule as Duplicate: a context node alone, else the live selection.
        return context_node_id >= 0 || layoutSelectionCount() >= 1;
    }
    return false;
}

std::vector<int> NodeGraphWidget::copyableSelection(int context_node_id) const {
    ImNodes::EditorContextSet(m_context);
    std::unordered_set<int> chosen;
    if (context_node_id >= 0) {
        if (const Group *group = m_engine.groupById(context_node_id)) {
            if (group->collapsed)
                chosen.insert(group->member_node_ids.begin(), group->member_node_ids.end());
        } else {
            for (const GraphNode &node : m_engine.nodes()) {
                if (node.node_id == context_node_id)
                    chosen.insert(node.node_id);
            }
        }
    } else {
        bool has_stale = false;
        for (int id : liveSelection(&has_stale)) {
            if (const Group *group = m_engine.groupById(id)) {
                if (group->collapsed)
                    chosen.insert(group->member_node_ids.begin(), group->member_node_ids.end());
            } else {
                chosen.insert(id);
            }
        }
    }
    std::vector<int> ordered;
    ordered.reserve(chosen.size());
    for (const GraphNode &node : m_engine.nodes()) {
        if (chosen.count(node.node_id))
            ordered.push_back(node.node_id);
    }
    return ordered;
}

void NodeGraphWidget::runCanvasEditCommand(CanvasEditCommand command, int context_node_id) {
    switch (command) {
    case CanvasEditCommand::Duplicate:
        if (m_actions.duplicateComponent) {
            if (context_node_id >= 0)
                (void)m_actions.duplicateComponent(context_node_id);
            else {
                const std::vector<int> live = liveSelection(nullptr);
                // One gesture, one record: a multi-node Edit-menu Duplicate is opened and
                // committed as one undo record, as the canvas's Delete is.
                const bool grouped = live.size() > 1 && m_actions.beginEditGroup;
                if (grouped)
                    m_actions.beginEditGroup("Duplicate selection");
                for (int id : live)
                    (void)m_actions.duplicateComponent(id);
                if (grouped)
                    (void)m_actions.endEditGroup();
            }
        }
        break;
    case CanvasEditCommand::Copy: {
        if (m_actions.copyComponents) {
            const std::vector<int> targets = copyableSelection(context_node_id);
            if (!targets.empty())
                (void)m_actions.copyComponents(targets);
        }
        break;
    }
    case CanvasEditCommand::Paste:
        pasteFromClipboard(clipboardAnchorEditor());
        break;
    case CanvasEditCommand::Remove:
        // Without a context node, remove the selection exactly as the Delete key does: one undo
        // record covering the selected links and nodes, with the position-cache cleanup.
        if (m_actions.removeComponent) {
            if (context_node_id >= 0)
                (void)m_actions.removeComponent(context_node_id);
            else
                deleteSelection();
        }
        break;
    case CanvasEditCommand::SelectAll: {
        // Only nodes the pool still holds can join an ImNodes selection: a collapsed
        // subcircuit's members left the pool, and SelectNode() asserts on an unknown id.
        ImNodes::EditorContextSet(m_context);
        ImNodes::ClearNodeSelection();
        for (const auto &node : m_engine.nodes()) {
            if (m_registered_in_pool.count(node.node_id) &&
                !m_hidden_last_frame.count(node.node_id))
                ImNodes::SelectNode(node.node_id);
        }
        break;
    }
    case CanvasEditCommand::AlignLeft:
        alignSelection(AlignMode::Left);
        break;
    case CanvasEditCommand::AlignRight:
        alignSelection(AlignMode::Right);
        break;
    case CanvasEditCommand::AlignTop:
        alignSelection(AlignMode::Top);
        break;
    case CanvasEditCommand::AlignBottom:
        alignSelection(AlignMode::Bottom);
        break;
    case CanvasEditCommand::AlignCentreVertical:
        alignSelection(AlignMode::CentreHorizontally);
        break;
    case CanvasEditCommand::AlignCentreHorizontal:
        alignSelection(AlignMode::CentreVertically);
        break;
    case CanvasEditCommand::DistributeHorizontal:
        distributeSelection(DistributeAxis::Horizontal);
        break;
    case CanvasEditCommand::DistributeVertical:
        distributeSelection(DistributeAxis::Vertical);
        break;
    case CanvasEditCommand::AutoLayout:
        autoLayout();
        break;
    case CanvasEditCommand::SnapSelectionToGrid:
        snapSelectionToGrid();
        break;
    case CanvasEditCommand::Rotate90: {
        // Rotation (TRS-90) steps the glyph and footprint together: one undo record for the whole
        // selection.
        std::vector<int> targets;
        if (context_node_id >= 0)
            targets.push_back(context_node_id);
        else
            targets = liveSelection(nullptr);
        if (targets.empty())
            break;
        if (m_actions.rotateNodes) {
            const std::string error = m_actions.rotateNodes(targets);
            if (!error.empty())
                showNotice(error, ImGui::GetTime());
        }
        break;
    }
    }
}

void NodeGraphWidget::drawAlignSubmenu(bool require_context_selected, int context_node) {
    // Called from the app's Edit menu too, where the current editor context is not the canvas's.
    ImNodes::EditorContextSet(m_context);
    // Layout acts on the selection, so it needs two or more selected nodes; the canvas context
    // menu additionally requires the node that was clicked to be in the selection.
    const bool can_layout = layoutSelectionCount() >= 2 &&
                            (!require_context_selected || ImNodes::IsNodeSelected(context_node));
    if (ImGui::BeginMenu("Align", can_layout)) {
        if (ImGui::MenuItem("Left"))
            alignSelection(AlignMode::Left);
        if (ImGui::MenuItem("Right"))
            alignSelection(AlignMode::Right);
        if (ImGui::MenuItem("Top"))
            alignSelection(AlignMode::Top);
        if (ImGui::MenuItem("Bottom"))
            alignSelection(AlignMode::Bottom);
        ImGui::Separator();
        if (ImGui::MenuItem("Centre on Vertical Line (same x)"))
            alignSelection(AlignMode::CentreHorizontally);
        if (ImGui::MenuItem("Centre on Horizontal Line (same y)"))
            alignSelection(AlignMode::CentreVertically);
        ImGui::EndMenu();
    }
}

void NodeGraphWidget::drawDistributeSubmenu(bool require_context_selected, int context_node) {
    ImNodes::EditorContextSet(m_context);
    const bool can_layout = layoutSelectionCount() >= 2 &&
                            (!require_context_selected || ImNodes::IsNodeSelected(context_node));
    if (ImGui::BeginMenu("Distribute", can_layout)) {
        if (ImGui::MenuItem("Horizontally"))
            distributeSelection(DistributeAxis::Horizontal);
        if (ImGui::MenuItem("Vertically"))
            distributeSelection(DistributeAxis::Vertical);
        ImGui::EndMenu();
    }
}
