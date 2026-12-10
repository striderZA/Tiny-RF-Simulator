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

# Default cubic: tangents follow each pin's outward normal, so a backwards-facing pin bends the wire
# away from its body instead of into it.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[const float                line_segments_per_length)
{
    IM_ASSERT(]=]
    [=[const float                line_segments_per_length, ImVec2 start_dir, ImVec2 end_dir)
{
    IM_ASSERT(]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[ImSwap(start, end);
    }

    const float  link_length]=]
    [=[ImSwap(start, end);
        ImSwap(start_dir, end_dir);
    }

    const float  link_length]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[const ImVec2 offset = ImVec2(0.25f * link_length, 0.f);]=]
    [=[const float offset = 0.25f * link_length;]=])
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[cubic_bezier.P1 = start + offset;
    cubic_bezier.P2 = end - offset;]=]
    [=[cubic_bezier.P1 = start + start_dir * offset;
    cubic_bezier.P2 = end + end_dir * offset;]=])

# Shared link route. Every consumer below calls it, so the wire drawn, hovered, box-selected,
# previewed, and minimapped is the same polyline. The default cubic is used whenever it stays clear
# of both endpoint bodies. Otherwise (a pin facing away from the other end, so the cubic loops
# through its own body) the route leaves each pin along its normal, follows the shortest path of
# straight legs around the blocking body's clearance outline, and enters the other pin from outside.
# The obstacles are the two endpoint nodes only: a wire that crosses an unrelated node keeps its
# cubic, as before. Each leg is a straight cubic, so it draws and hit-tests with the stock curve code.
rfsim_imnodes_replace(RFSIM_IMNODES_CPP
    [=[inline bool RectangleOverlapsBezier(const ImRect& rectangle, const CubicBezier& cubic_bezier)]=]
    [=[// [SECTION] rfsim link routing (node_graph/AGENTS.md, Connector anchors)
constexpr int   kRfLinkMaxSegments = 12;
constexpr float kRfLinkStub = 16.0f;      // px a detoured wire leaves a pin before turning
constexpr float kRfLinkClearance = 12.0f; // px a detoured wire keeps from a body
constexpr int   kRfLinkSamples = 64;      // samples per cubic when testing it against a body

struct RfLinkRoute
{
    int         Count;
    CubicBezier Seg[kRfLinkMaxSegments];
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

inline bool RfCubicCrossesBody(const CubicBezier& cb, const ImRect& r)
{
    if (RfIsEmpty(r))
        return false;
    // A Bézier stays within its control-point bounds; avoid sampling ordinary clear links.
    ImRect bounds(cb.P0, cb.P0);
    bounds.Add(cb.P1);
    bounds.Add(cb.P2);
    bounds.Add(cb.P3);
    if (!bounds.Overlaps(r))
        return false;
    ImVec2 prev = cb.P0;
    for (int k = 1; k <= kRfLinkSamples; ++k)
    {
        const ImVec2 cur = EvalCubicBezier(
            static_cast<float>(k) / kRfLinkSamples, cb.P0, cb.P1, cb.P2, cb.P3);
        if (RfSegmentCrossesBody(prev, cur, r))
