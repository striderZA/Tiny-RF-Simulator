# Define imnodes library. The pinned source is compiled from a generated copy in the build tree,
# with a small adapter (node_graph/AGENTS.md, Connector anchors). ImNodes::SetPinAnchor places a
# pin at an explicit screen point, so a rotated footprint's pins hover, link, and draw where their
# glyph is drawn. Every link is drawn, hovered, box-selected, previewed while dragged, and minimapped
# along one route (BuildRfLinkRoute), so all of them agree on the wire's geometry. Each adapter edit
# is a single substitution that must match, so an upstream change fails configure instead of silently
# dropping the adapter. Output is rewritten only when it changes.
set(RFSIM_IMNODES_ADAPT_DIR "${CMAKE_BINARY_DIR}/imnodes_adapted")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${imnodes_SOURCE_DIR}/imnodes.h"
    "${imnodes_SOURCE_DIR}/imnodes_internal.h"
    "${imnodes_SOURCE_DIR}/imnodes.cpp")

function(rfsim_imnodes_replace var from to)
    string(FIND "${${var}}" "${from}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR "imnodes adapter: upstream text not found: ${from}")
    endif()
    string(REPLACE "${from}" "${to}" out "${${var}}")
    set(${var} "${out}" PARENT_SCOPE)
endfunction()

# Replaces a whole namespace-scope function: from its signature through the first "}" at column 0.
function(rfsim_imnodes_replace_function var signature to)
    string(FIND "${${var}}" "${signature}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR "imnodes adapter: upstream function not found: ${signature}")
    endif()
    string(SUBSTRING "${${var}}" ${pos} -1 tail)
    string(FIND "${tail}" "\n}\n" close)
    if(close EQUAL -1)
        message(FATAL_ERROR "imnodes adapter: end of upstream function not found: ${signature}")
    endif()
    math(EXPR end "${pos} + ${close} + 3")
    string(SUBSTRING "${${var}}" 0 ${pos} head)
    string(SUBSTRING "${${var}}" ${end} -1 rest)
    set(${var} "${head}${to}${rest}" PARENT_SCOPE)
endfunction()

function(rfsim_imnodes_write path text)
    set(old "")
    if(EXISTS "${path}")
        file(READ "${path}" old)
    endif()
    if(NOT "${old}" STREQUAL "${text}")
        file(WRITE "${path}" "${text}")
    endif()
endfunction()

file(READ "${imnodes_SOURCE_DIR}/imnodes.h" RFSIM_IMNODES_H)
file(READ "${imnodes_SOURCE_DIR}/imnodes_internal.h" RFSIM_IMNODES_INTERNAL_H)
file(READ "${imnodes_SOURCE_DIR}/imnodes.cpp" RFSIM_IMNODES_CPP)

rfsim_imnodes_replace(RFSIM_IMNODES_INTERNAL_H
    [=[Pos; // screen-space coordinates]=]
    [=[Pos; // screen-space coordinates
    bool HasAnchor = false;
    ImVec2 AnchorDirection;
    ImRect AnchorBody;]=])

# Pin anchors: an anchored pin keeps its screen point and outward normal through EndNode.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[pin.Pos = GetScreenSpacePinCoordinates(]=]
    [=[if (!pin.HasAnchor) pin.Pos = GetScreenSpacePinCoordinates(]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[pin.ColorStyle.Hovered = GImNodes->Style.Colors[ImNodesCol_PinHovered];]=]
    [=[pin.ColorStyle.Hovered = GImNodes->Style.Colors[ImNodesCol_PinHovered]; pin.HasAnchor = false;]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[inline CubicBezier GetCubicBezier(]=]
    [=[inline ImVec2 PinDirection(const ImPinData& pin) { return pin.HasAnchor ? pin.AnchorDirection : ImVec2(pin.Type == ImNodesAttributeType_Input ? -1.f : 1.f, 0.f); }

inline CubicBezier GetCubicBezier(]=])

# Shared link route. Every consumer below calls it, so the wire drawn, hovered, box-selected,
# previewed, and minimapped is the same polyline. Each leg is a straight segment with sharp
# corners: the route leaves each pin along a stub of at least kLinkRouteMinBend graph-space units,
# follows the shortest straight path around the endpoint bodies' clearance outlines when blocked,
# and enters the other pin from outside. The obstacles are the two endpoint nodes only: a wire that
# crosses an unrelated node keeps its direct route.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[inline bool RectangleOverlapsBezier(const ImRect& rectangle, const CubicBezier& cubic_bezier)]=]
    [=[// [SECTION] rfsim link routing (node_graph/AGENTS.md, Connector anchors)
// Every route is a polyline of straight segments with sharp corners. Both ends leave their pin
// along a stub of at least kLinkRouteMinBend graph-space units before the first bend, so a wire
// never turns at a component edge. Drawing, hover, box selection, body clearance, drag preview,
// and the minimap all consume the same segment list; `unit` maps graph-space units into the target
// space (1 on the canvas, MiniMapScaling on the minimap).
constexpr int   kRfLinkMaxSegments = 12;
constexpr float kRfLinkClearance = 12.0f; // graph-space px a detoured wire keeps from a body

struct RfLinkSegment
{
    ImVec2 A, B;
};

struct RfLinkRoute
{
    int           Count;
    RfLinkSegment Seg[kRfLinkMaxSegments];
};

inline bool RfIsEmpty(const ImRect& r) { return r.Min.x >= r.Max.x || r.Min.y >= r.Max.y; }

// True when the segment a-b passes through the open interior of r; touching an edge does not count.
inline bool RfSegmentCrossesBody(const ImVec2 a, const ImVec2 b, const ImRect& r)
{
    if (RfIsEmpty(r))
        return false;
    const ImVec2 d = b - a;
    const float  p[4] = {-d.x, d.x, -d.y, d.y};
    const float  q[4] = {a.x - r.Min.x, r.Max.x - a.x, a.y - r.Min.y, r.Max.y - a.y};
    float        t0 = 0.0f;
    float        t1 = 1.0f;
    for (int i = 0; i < 4; ++i)
    {
        if (p[i] == 0.0f)
        {
            if (q[i] <= 0.0f)
                return false;
            continue;
        }
        const float t = q[i] / p[i];
        if (p[i] < 0.0f)
            t0 = ImMax(t0, t);
        else
            t1 = ImMin(t1, t);
        if (t0 >= t1)
            return false;
    }
    return true;
}

inline float RfDistanceToSegment(const ImVec2 p, const ImVec2 a, const ImVec2 b)
{
    const ImVec2 d = b - a;
    const float  len2 = ImLengthSqr(d);
    if (len2 <= 0.0f)
        return ImSqrt(ImLengthSqr(p - a));
    float t = ((p.x - a.x) * d.x + (p.y - a.y) * d.y) / len2;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    const ImVec2 closest = a + d * t;
    return ImSqrt(ImLengthSqr(p - closest));
}

inline void RfAddSegment(RfLinkRoute& route, const ImVec2 a, const ImVec2 b)
{
    if (ImLengthSqr(b - a) <= 1e-8f || route.Count >= kRfLinkMaxSegments)
        return;
    route.Seg[route.Count++] = RfLinkSegment{a, b};
}

// A stub point at least `stub` graph-space units from `pin` whose segment clears both endpoint
// bodies. The pin's outward normal is preferred; close endpoints may block it, so perpendicular
// directions are tried before the stub is shortened as a last resort.
inline ImVec2 RfStubPoint(
    const ImVec2  pin,
    const ImVec2  normal,
    const ImRect& start_body,
    const ImRect& end_body,
    const float   stub)
{
    auto clear = [&](const ImVec2 tip) {
        return !RfSegmentCrossesBody(pin, tip, start_body) &&
               !RfSegmentCrossesBody(pin, tip, end_body);
    };
    const ImVec2 directions[3] = {
        normal, ImVec2(-normal.y, normal.x), ImVec2(normal.y, -normal.x)};
    for (const ImVec2& direction : directions)
    {
        const ImVec2 tip = pin + direction * stub;
        if (clear(tip))
            return tip;
    }
    float length = stub * 0.5f;
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        const ImVec2 tip = pin + normal * length;
        if (clear(tip))
            return tip;
        length *= 0.5f;
    }
    return pin;
}

// Route between two pins. start_dir/end_dir are the pins' outward normals; `unit` scales the stub
// and clearance into the target space (MiniMapScaling on the minimap, 1 on the canvas).
inline void BuildRfLinkRoute(
    RfLinkRoute&               route,
    ImVec2                     start,
    ImVec2                     end,
    const ImNodesAttributeType start_type,
    ImVec2                     start_dir,
    ImVec2                     end_dir,
    ImRect                     start_body,
    ImRect                     end_body,
    const float                unit)
{
    if (start_type == ImNodesAttributeType_Input)
    {
        ImSwap(start, end);
        ImSwap(start_dir, end_dir);
        ImSwap(start_body, end_body);
    }

    route.Count = 0;
    const float  stub = kLinkRouteMinBend * unit;
    const ImVec2 s = RfStubPoint(start, start_dir, start_body, end_body, stub);
    const ImVec2 e = RfStubPoint(end, end_dir, start_body, end_body, stub);
    auto legClear = [&](const ImVec2 a, const ImVec2 b) {
        return !RfSegmentCrossesBody(a, b, start_body) && !RfSegmentCrossesBody(a, b, end_body);
    };
    if (legClear(s, e))
    {
        RfAddSegment(route, start, s);
        RfAddSegment(route, s, e);
        RfAddSegment(route, e, end);
        return;
    }

    // Detour: nodes are the two stub ends and the four clearance corners of each endpoint body.
    const float  clearance = kRfLinkClearance * unit;
    const ImRect bodies[2] = {start_body, end_body};
    ImVec2       nodes[10];
    int          n = 0;
    nodes[n++] = s;
    nodes[n++] = e;
    for (const ImRect& body : bodies)
    {
        if (RfIsEmpty(body))
            continue;
        const ImVec2 inset(clearance, clearance);
        const ImVec2 lo = body.Min - inset;
        const ImVec2 hi = body.Max + inset;
        nodes[n++] = lo;
        nodes[n++] = ImVec2(hi.x, lo.y);
        nodes[n++] = hi;
        nodes[n++] = ImVec2(lo.x, hi.y);
    }

    // Shortest visible path from s to e over the nodes (dense Dijkstra; at most ten nodes).
    float dist[10];
    int   prev[10];
    bool  done[10];
    for (int i = 0; i < n; ++i)
    {
        dist[i] = FLT_MAX;
        prev[i] = -1;
        done[i] = false;
    }
    dist[0] = 0.0f;
    for (;;)
    {
        int u = -1;
        for (int i = 0; i < n; ++i)
        {
            if (!done[i] && dist[i] < FLT_MAX && (u == -1 || dist[i] < dist[u]))
                u = i;
        }
        if (u == -1 || u == 1)
            break;
        done[u] = true;
        for (int v = 0; v < n; ++v)
        {
            if (done[v] || !legClear(nodes[u], nodes[v]))
                continue;
            const float cand = dist[u] + ImSqrt(ImLengthSqr(nodes[v] - nodes[u]));
            if (cand < dist[v])
            {
                dist[v] = cand;
                prev[v] = u;
            }
        }
    }
    if (dist[1] == FLT_MAX)
    {
        if (legClear(start, end))
        {
            RfAddSegment(route, start, end);
            return;
        }
        // Overlapping bodies: keep both stubs attached even when no clear path exists.
        RfAddSegment(route, start, s);
        RfAddSegment(route, s, e);
        RfAddSegment(route, e, end);
        return;
    }

    ImVec2 pts[12];
    int    np = 0;
    int    path[10];
    int    len = 0;
    for (int v = 1; v != -1; v = prev[v])
        path[len++] = v;
    pts[np++] = start;
    for (int k = len - 1; k >= 0; --k)
        pts[np++] = nodes[path[k]];
    pts[np++] = end;
    for (int k = 0; k + 1 < np; ++k)
        RfAddSegment(route, pts[k], pts[k + 1]);
}

// A pin's body for routing: the RF body it was anchored to, or its ImNodes node rect when unanchored.
inline ImRect RfPinBody(const ImNodesEditorContext& editor, const ImPinData& pin)
{
    return pin.HasAnchor ? pin.AnchorBody : editor.Nodes.Pool[pin.ParentNodeIdx].Rect;
}

// The canvas route of a link, from its pins' current screen positions, anchors, and bodies.
inline void RfCanvasLinkRoute(RfLinkRoute& route, const ImLinkData& link)
{
    const ImNodesEditorContext& editor = EditorContextGet();
    const ImPinData&            start_pin = editor.Pins.Pool[link.StartPinIdx];
    const ImPinData&            end_pin = editor.Pins.Pool[link.EndPinIdx];
    BuildRfLinkRoute(
        route,
        start_pin.Pos,
        end_pin.Pos,
        start_pin.Type,
        PinDirection(start_pin),
        PinDirection(end_pin),
        RfPinBody(editor, start_pin),
        RfPinBody(editor, end_pin),
        1.0f);
}

inline void RfAddRouteLines(ImDrawList* dl, const RfLinkRoute& route, const ImU32 color, const float thickness)
{
    if (route.Count <= 0)
        return;
    ImVec2 points[kRfLinkMaxSegments + 1];
    points[0] = route.Seg[0].A;
    for (int s = 0; s < route.Count; ++s)
        points[s + 1] = route.Seg[s].B;
    dl->AddPolyline(points, route.Count + 1, color, thickness);
}

inline bool RectangleOverlapsBezier(const ImRect& rectangle, const CubicBezier& cubic_bezier)]=])

rfsim_imnodes_replace_function(RFSIM_IMNODES_CPP
    [=[inline bool RectangleOverlapsLink(]=]
    [=[inline bool RectangleOverlapsLink(
    const ImRect&              rectangle,
    const ImVec2&              start,
    const ImVec2&              end,
    const ImNodesAttributeType start_type,
    const ImVec2               start_dir,
    const ImVec2               end_dir,
    const ImRect&              start_body,
    const ImRect&              end_body)
{
    RfLinkRoute route;
    BuildRfLinkRoute(
        route,
        start,
        end,
        start_type,
        start_dir,
        end_dir,
        start_body,
        end_body,
        1.0f);
    if (route.Count == 0)
        return rectangle.Contains(start);

    // First level: reject when the whole polyline stays outside the rectangle.
    ImVec2 lo = route.Seg[0].A;
    ImVec2 hi = route.Seg[0].A;
    for (int s = 0; s < route.Count; ++s)
    {
        const ImVec2 points[2] = {route.Seg[s].A, route.Seg[s].B};
        for (const ImVec2& p : points)
        {
            lo.x = ImMin(lo.x, p.x);
            lo.y = ImMin(lo.y, p.y);
            hi.x = ImMax(hi.x, p.x);
            hi.y = ImMax(hi.y, p.y);
        }
    }
    if (!rectangle.Overlaps(ImRect(lo, hi)))
        return false;

    // Either endpoint trivially inside the rectangle.
    if (rectangle.Contains(route.Seg[0].A) || rectangle.Contains(route.Seg[route.Count - 1].B))
        return true;

    // Second level: test each straight segment of the route.
    for (int s = 0; s < route.Count; ++s)
    {
        if (RectangleOverlapsLineSegment(rectangle, route.Seg[s].A, route.Seg[s].B))
            return true;
    }
    return false;
}
]=])

# Box select: the link's pins (anchored or not) and bodies, the same route as the canvas.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[            const ImVec2 start = GetScreenSpacePinCoordinates(
                node_start_rect, pin_start.AttributeRect, pin_start.Type);
            const ImVec2 end =
                GetScreenSpacePinCoordinates(node_end_rect, pin_end.AttributeRect, pin_end.Type);]=]
    [=[            const ImVec2 start = GetScreenSpacePinCoordinates(editor, pin_start);
            const ImVec2 end = GetScreenSpacePinCoordinates(editor, pin_end);]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[RectangleOverlapsLink(box_rect, start, end, pin_start.Type)]=]
    [=[RectangleOverlapsLink(
                box_rect,
                start,
                end,
                pin_start.Type,
                PinDirection(pin_start),
                PinDirection(pin_end),
                RfPinBody(editor, pin_start),
                RfPinBody(editor, pin_end))]=])

# Pending wire while dragging: a free end has no body and leaves against the start pin's normal.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[        const CubicBezier cubic_bezier = GetCubicBezier(
            start_pos, end_pos, start_pin.Type, GImNodes->Style.LinkLineSegmentsPerLength);]=]
    [=[        const ImPinData* snap_pin =
            should_snap ? &editor.Pins.Pool[GImNodes->HoveredPinIdx.Value()] : nullptr;
        RfLinkRoute route;
        BuildRfLinkRoute(
            route,
            start_pos,
            end_pos,
            start_pin.Type,
            PinDirection(start_pin),
            snap_pin ? PinDirection(*snap_pin)
                     : ImVec2(-PinDirection(start_pin).x, -PinDirection(start_pin).y),
            RfPinBody(editor, start_pin),
            snap_pin ? RfPinBody(editor, *snap_pin) : ImRect(),
            1.0f);]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[#if IMGUI_VERSION_NUM < 18000
        GImNodes->CanvasDrawList->AddBezierCurve(
#else
        GImNodes->CanvasDrawList->AddBezierCubic(
#endif
            cubic_bezier.P0,
            cubic_bezier.P1,
            cubic_bezier.P2,
            cubic_bezier.P3,
            GImNodes->Style.Colors[ImNodesCol_Link],
            GImNodes->Style.LinkThickness,
            cubic_bezier.NumSegments);]=]
    [=[        RfAddRouteLines(
            GImNodes->CanvasDrawList,
            route,
            GImNodes->Style.Colors[ImNodesCol_Link],
            GImNodes->Style.LinkThickness);]=])

# Hover: the wire is hit where its route passes within LinkHoverDistance.
rfsim_imnodes_replace_function(RFSIM_IMNODES_CPP
    [=[ImOptionalIndex ResolveHoveredLink(]=]
    [=[ImOptionalIndex ResolveHoveredLink(
    const ImObjectPool<ImLinkData>& links,
    const ImObjectPool<ImPinData>&  pins)
{
    float           smallest_distance = FLT_MAX;
    ImOptionalIndex link_idx_with_smallest_distance;

    // There are two ways a link can be detected as "hovered".
    // 1. The link is within hover distance to the mouse. The closest such link is selected as being
    // hovered over.
    // 2. If the link is connected to the currently hovered pin.
    //
    // The latter is a requirement for link detaching with drag click to work, as both a link and
    // pin are required to be hovered over for the feature to work.

    for (int idx = 0; idx < links.Pool.Size; ++idx)
    {
        if (!links.InUse[idx])
        {
            continue;
        }

        const ImLinkData& link = links.Pool[idx];

        // A visible wire may cross the transparent title or padding of its own endpoint.
        // Keep opaque RF bodies and unrelated nodes ahead of wires in the depth stack.
        if (GImNodes->HoveredNodeIdx.HasValue())
        {
            const int node_idx = GImNodes->HoveredNodeIdx.Value();
            const ImPinData& start = pins.Pool[link.StartPinIdx];
            const ImPinData& end = pins.Pool[link.EndPinIdx];
            const auto visible_at_endpoint = [&](const ImPinData& pin) {
                return pin.ParentNodeIdx == node_idx && pin.HasAnchor &&
                       !pin.AnchorBody.Contains(GImNodes->MousePos);
            };
            if (!visible_at_endpoint(start) && !visible_at_endpoint(end))
                continue;
        }

        // If there is a hovered pin links can only be considered hovered if they use that pin
        if (GImNodes->HoveredPinIdx.HasValue())
        {
            if (GImNodes->HoveredPinIdx == link.StartPinIdx ||
                GImNodes->HoveredPinIdx == link.EndPinIdx)
            {
                return idx;
            }
            continue;
        }

        RfLinkRoute route;
        RfCanvasLinkRoute(route, link);
        const float hover_distance = GImNodes->Style.LinkHoverDistance;
        for (int s = 0; s < route.Count; ++s)
        {
            const RfLinkSegment& seg = route.Seg[s];
            const ImVec2 lo(
                ImMin(seg.A.x, seg.B.x) - hover_distance, ImMin(seg.A.y, seg.B.y) - hover_distance);
            const ImVec2 hi(
                ImMax(seg.A.x, seg.B.x) + hover_distance, ImMax(seg.A.y, seg.B.y) + hover_distance);
            if (GImNodes->MousePos.x < lo.x || GImNodes->MousePos.x > hi.x ||
                GImNodes->MousePos.y < lo.y || GImNodes->MousePos.y > hi.y)
                continue;
            const float distance = RfDistanceToSegment(GImNodes->MousePos, seg.A, seg.B);
            if (distance < hover_distance && distance < smallest_distance)
            {
                smallest_distance = distance;
                link_idx_with_smallest_distance = idx;
            }
        }
    }

    return link_idx_with_smallest_distance;
}
]=])

# Resolve visible endpoint wires even when the pointer lies in their node's transparent chrome.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[        if (!GImNodes->HoveredNodeIdx.HasValue())
        {
            GImNodes->HoveredLinkIdx = ResolveHoveredLink(editor.Links, editor.Pins);
        }]=]
    [=[        GImNodes->HoveredLinkIdx = ResolveHoveredLink(editor.Links, editor.Pins);
        if (GImNodes->HoveredLinkIdx.HasValue() && GImNodes->HoveredNodeIdx.HasValue())
            GImNodes->HoveredNodeIdx.Reset();]=])

rfsim_imnodes_replace_function(RFSIM_IMNODES_CPP
    [=[void DrawLink(ImNodesEditorContext& editor, const int link_idx)]=]
    [=[void DrawLink(ImNodesEditorContext& editor, const int link_idx)
{
    const ImLinkData& link = editor.Links.Pool[link_idx];

    RfLinkRoute route;
    RfCanvasLinkRoute(route, link);

    const bool link_hovered =
        GImNodes->HoveredLinkIdx == link_idx &&
        editor.ClickInteraction.Type != ImNodesClickInteractionType_BoxSelection;

    if (link_hovered)
    {
        GImNodes->HoveredLinkIdx = link_idx;
    }

    // It's possible for a link to be deleted in begin_link_interaction. A user
    // may detach a link, resulting in the link wire snapping to the mouse
    // position.
    //
    // In other words, skip rendering the link if it was deleted.
    if (GImNodes->DeletedLinkIdx == link_idx)
    {
        return;
    }

    ImU32 link_color = link.ColorStyle.Base;
    if (editor.SelectedLinkIndices.contains(link_idx))
    {
        link_color = link.ColorStyle.Selected;
    }
    else if (link_hovered)
    {
        link_color = link.ColorStyle.Hovered;
    }

    RfAddRouteLines(GImNodes->CanvasDrawList, route, link_color, GImNodes->Style.LinkThickness);
}
]=])

rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[const ImRect& parent_node_rect = editor.Nodes.Pool[pin.ParentNodeIdx].Rect;
    return GetScreenSpacePinCoordinates(parent_node_rect, pin.AttributeRect, pin.Type);]=]
    [=[if (pin.HasAnchor) return pin.Pos;
    const ImRect& parent_node_rect = editor.Nodes.Pool[pin.ParentNodeIdx].Rect;
    return GetScreenSpacePinCoordinates(parent_node_rect, pin.AttributeRect, pin.Type);]=])

rfsim_imnodes_replace_function(RFSIM_IMNODES_CPP
    [=[static void MiniMapDrawLink(ImNodesEditorContext& editor, const int link_idx)]=]
    [=[static void MiniMapDrawLink(ImNodesEditorContext& editor, const int link_idx)
{
    const ImLinkData& link = editor.Links.Pool[link_idx];
    const ImPinData&  start_pin = editor.Pins.Pool[link.StartPinIdx];
    const ImPinData&  end_pin = editor.Pins.Pool[link.EndPinIdx];

    // The canvas route, in minimap space: points and bodies scale, and so do the stub and clearance.
    RfLinkRoute route;
    BuildRfLinkRoute(
        route,
        ScreenSpaceToMiniMapSpace(editor, start_pin.Pos),
        ScreenSpaceToMiniMapSpace(editor, end_pin.Pos),
        start_pin.Type,
        PinDirection(start_pin),
        PinDirection(end_pin),
        ScreenSpaceToMiniMapSpace(editor, RfPinBody(editor, start_pin)),
        ScreenSpaceToMiniMapSpace(editor, RfPinBody(editor, end_pin)),
        editor.MiniMapScaling);

    // It's possible for a link to be deleted in begin_link_interaction. A user
    // may detach a link, resulting in the link wire snapping to the mouse
    // position.
    //
    // In other words, skip rendering the link if it was deleted.
    if (GImNodes->DeletedLinkIdx == link_idx)
    {
        return;
    }

    const ImU32 link_color =
        GImNodes->Style.Colors
            [editor.SelectedLinkIndices.contains(link_idx) ? ImNodesCol_MiniMapLinkSelected
                                                           : ImNodesCol_MiniMapLink];

    RfAddRouteLines(
        GImNodes->CanvasDrawList,
        route,
        link_color,
        GImNodes->Style.LinkThickness * editor.MiniMapScaling);
}
]=])

# Public declarations: the pin anchor, and the drawn route of a link as cubic segments (the seam
# the connector test reads back). Both the header and the source carry the same definitions.
set(RFSIM_IMNODES_DECL [=[
// rfsim adapter (node_graph/AGENTS.md, Connector anchors): place pin `id` at a screen-space point.
namespace IMNODES_NAMESPACE {
void SetPinAnchor(int id, ImVec2 screen_pos, ImVec2 direction, ImVec2 body_min, ImVec2 body_max);
} // namespace IMNODES_NAMESPACE

// rfsim adapter (node_graph/AGENTS.md, Local Contracts): minimum graph-space stub from a pin to
// the first bend point of its link route (scaled only when a consumer renders in another space).
namespace IMNODES_NAMESPACE {
inline constexpr float kLinkRouteMinBend = 16.0f;
} // namespace IMNODES_NAMESPACE

// rfsim adapter (node_graph/AGENTS.md, Local Contracts): one straight segment of a link's drawn
// route. p1 and p2 divide p0->p3 evenly, so the segment is straight; num_segments is 1.
namespace IMNODES_NAMESPACE {
struct LinkRouteSegment {
    ImVec2 p0, p1, p2, p3;
    int    num_segments;
};
// The route link `link_id` is drawn, hovered, and box-selected along, as straight segments. Returns
// the segment count; fills at most `max_segments` entries.
int GetLinkRouteSegments(int link_id, LinkRouteSegment* out, int max_segments);
} // namespace IMNODES_NAMESPACE
]=])
string(APPEND RFSIM_IMNODES_H "${RFSIM_IMNODES_DECL}")
string(APPEND RFSIM_IMNODES_CPP [=[

// rfsim adapter (node_graph/AGENTS.md, Connector anchors): an anchored pin keeps this Pos in DrawPin.
namespace IMNODES_NAMESPACE {
void SetPinAnchor(const int id, const ImVec2 screen_pos, const ImVec2 direction, const ImVec2 body_min, const ImVec2 body_max)
{
    ImNodesEditorContext& editor = EditorContextGet();
    const int pin_idx = ObjectPoolFind(editor.Pins, id);
    IM_ASSERT(pin_idx != -1);
    ImPinData& pin = editor.Pins.Pool[pin_idx];
    pin.Pos = screen_pos;
    pin.AnchorDirection = direction;
    pin.AnchorBody = ImRect(body_min, body_max);
    pin.HasAnchor = true;
}

int GetLinkRouteSegments(const int link_id, LinkRouteSegment* const out, const int max_segments)
{
    ImNodesEditorContext& editor = EditorContextGet();
    const int             link_idx = ObjectPoolFind(editor.Links, link_id);
    if (link_idx == -1)
        return 0;
    RfLinkRoute route;
    RfCanvasLinkRoute(route, editor.Links.Pool[link_idx]);
    for (int s = 0; s < route.Count && s < max_segments; ++s)
    {
        const RfLinkSegment& seg = route.Seg[s];
        const ImVec2 d = seg.B - seg.A;
        out[s] = LinkRouteSegment{
            seg.A, seg.A + d * (1.0f / 3.0f), seg.A + d * (2.0f / 3.0f), seg.B, 1};
    }
    return route.Count;
}
} // namespace IMNODES_NAMESPACE
]=])

file(MAKE_DIRECTORY "${RFSIM_IMNODES_ADAPT_DIR}")
rfsim_imnodes_write("${RFSIM_IMNODES_ADAPT_DIR}/imnodes.h" "${RFSIM_IMNODES_H}")
rfsim_imnodes_write("${RFSIM_IMNODES_ADAPT_DIR}/imnodes_internal.h" "${RFSIM_IMNODES_INTERNAL_H}")
rfsim_imnodes_write("${RFSIM_IMNODES_ADAPT_DIR}/imnodes.cpp" "${RFSIM_IMNODES_CPP}")
