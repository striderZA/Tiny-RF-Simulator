#pragma once

#include "pfb_channel_widget.h"
#include "pfb_channelizer_engine.h"
#include <memory>
#include <optional>
#include <string>
#include <vector>

class ComponentRegistry;
class SessionState;

// Owns the per-PFB channel views and their visibility flags. The app's old lockstep vectors were
// rebuilt by hand at six call sites and caused issue #37 (use-after-free). All lifecycle now
// funnels through this class, and the views are derived from the registry by sync() rather than
// by per-type branches at each add/duplicate/load/remove site.
class PFBViewManager {
  public:
    // Reconciles the views with the registry's PFBs, in registry order (the order
    // saveVisibility() pairs flags with): views of surviving PFBs keep their widgets and in-session
    // visibility, new PFBs get views with their persisted visibility, and views of removed PFBs are
    // destroyed. Must run after every component-set change, before views are drawn again.
    void sync(const ComponentRegistry &components, SessionState &state);
    void clear();
    void draw();
    void saveVisibility(const ComponentRegistry &components, SessionState &state) const;

    std::size_t size() const { return m_node_ids.size(); }
    std::vector<bool> &gridVisibility() { return m_show_pfb_grids; }

    // In-session visibility of the channel view built for one PFB node, or nullopt when the node
    // has no view. A swap moves the PFB to a new node, so the app carries the flag across.
    std::optional<bool> gridVisibilityFor(int node_id) const;
    void setGridVisibilityFor(int node_id, bool visible);

    // Window title of one PFB's channel view. It carries the PFB's engine id, not its position in
    // the registry, so a title (and ImGui's window identity) stays put when other PFBs come or go.
    static std::string windowTitle(int engine_id);

  private:
    // Graph node id of each view's PFB. Node ids are monotonic and are reset only by
    // ProjectSerializer::reset(), which clears the views first, so an id can never match a
    // different engine than the one its widget was built for.
    std::vector<int> m_node_ids;
    std::vector<std::unique_ptr<PFBChannelWidget>> m_pfb_grid_widgets;
    std::vector<bool> m_show_pfb_grids;
};
