#pragma once

#include "component_registry.h"
#include <cstdint>
#include <functional>
#include <optional>

using ComponentFactory =
    std::function<IComponentEngine *(ComponentRegistry &, NodeGraphEngine &, int)>;

class GraphEditorActions;

class CircuitRuntime {
  public:
    CircuitRuntime();

    IComponentEngine *createComponent(const ComponentFactory &factory);
    // Builds a component under an explicit component id and leaves the id counter alone. Only an
    // in-place replacement uses it, while the component that held `component_id` is still
    // registered; that predecessor must be removed before the command returns.
    IComponentEngine *createComponentWithId(const ComponentFactory &factory, int component_id);
    // Mints the built node's stable GUID on every creation path (TRS-69).
    // The serializer's migration overrides it through setNodeGuid.
    IComponentEngine *finishCreatedComponent(IComponentEngine *component);
    // Rebuilds a removed component under its original component, node, and pin ids, then rewires
    // its inputs the way connect() does. Refuses (nullptr, nothing changed) when either id is
    // live or the built node's pin lists differ from the arguments; the id counters are always
    // restored to their prior values (or the rebuilt ids when those are larger).
    IComponentEngine *restoreComponent(const ComponentFactory &factory, int component_id,
                                       int graph_node_id, const std::vector<int> &input_pins,
                                       const std::vector<int> &output_pins);
    bool removeComponent(int graph_node_id);
    LinkCreationResult connectWithReason(int start_pin_id, int end_pin_id);
    std::optional<int> connect(int start_pin_id, int end_pin_id);
    bool disconnect(int link_id);
    void update(double dt);
    void clearComponentsAndResetIds();
    std::uint64_t epoch() const;

    const NodeGraphEngine &graph() const;
    const ComponentRegistry &components() const;
    const ViewManager &viewManager() const;
    int nextComponentId() const;
    void setNextComponentId(int id);

    // Monotonic id counters. A transactional command that rolls back its insertion restores
    // these so a refused edit leaves later id allocation and the saved graph counters unchanged.
    struct IdCounters {
        int next_node_id = 1;
        int next_pin_id = 100;
        int next_link_id = 1000;
        int next_group_id = 50000;
        int next_boundary_pin_id = 100000;
        int next_component_id = 100;
        bool operator==(const IdCounters &) const = default;
    };
    IdCounters idCounters() const;
    void restoreIdCounters(const IdCounters &counters);

  private:
    friend class GraphEditorActions;

    NodeGraphEngine m_graph;
    ViewManager m_view_manager;
    ComponentRegistry m_components;
    int m_next_component_id = 100;
    std::uint64_t m_epoch = 0;
};
