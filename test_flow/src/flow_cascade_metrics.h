#pragma once

#include "flow_metrics.h"

#include <unordered_map>

namespace flow_cascade {

// Registers the circuit- and measurement-aware metrics (chain gain/NF/group delay,
// receiver performance, channel power/ACLR/OBW, harmonics and IM3) into `defs`.
void registerMetrics(std::unordered_map<std::string, MetricDefinition> &defs);

} // namespace flow_cascade
