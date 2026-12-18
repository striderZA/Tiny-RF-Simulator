#pragma once

#include "component_interface.h"
#include "flow_monte_carlo.h"
#include "flow_result.h"
#include "flow_types.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

class NodeGraphEngine;

// The once-per-run half of RunFlow(): the cycle check, one baseline snapshot and
// file-backed capture per targeted engine, the resolved slot kinds and the
// topological execution order. Each row then runs through runRow() from those
// same baselines, so a caller that runs many rows (FlowRunSession) pays for this
// preparation once instead of once per row. The caller owns the pre-flight
// (ValidateFlow()) and must keep `spec`, `components` and `graph` alive for the
// object's lifetime and keep the circuit unchanged while it is used.
class PreparedFlow {
  public:
    PreparedFlow(const FlowSpec &spec, std::span<IComponentEngine *const> components,
                 const NodeGraphEngine &graph);

    bool ok() const { return !m_failed; }
    // Valid only when !ok(): the fatal error the preparation reported.
    const FlowError &error() const { return m_error; }
    // One slot kind per condition, in FlowSpec::conditions order.
    const std::vector<ConditionSlotKind> &slotKinds() const { return m_slot_kinds; }

    // Runs one planned row from the captured baselines. Returns false with `error`
    // set on a fatal row failure, after every baseline has been restored. Engine
    // exceptions propagate; the caller owns restoration in that case.
    bool runRow(const FlowRowPlan &planned, FlowRow *row, FlowError *error);

  private:
    std::string restoreBaselines();

    const FlowSpec &m_spec;
    std::span<IComponentEngine *const> m_components;
    const NodeGraphEngine &m_graph;
    std::vector<int> m_order;
    std::vector<std::pair<int, nlohmann::json>> m_baselines;
    // In-memory file data per baseline, parallel to `m_baselines`.
    std::vector<std::shared_ptr<const FileBackedState>> m_pinned_files;
    std::vector<ConditionSlotKind> m_slot_kinds;
    bool m_failed = false;
    FlowError m_error;
};
