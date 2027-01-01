#pragma once

#include "component_library.h"
#include "mismatch_analysis.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"

#include <string>
#include <vector>

// UI-free bridge from an evaluated RF Budget path to the mismatch-aware 2-port S-parameter
// cascade. Library stages with a 2-port S-parameter data file use the complete Touchstone
// matrix (and any part-JSON noise-parameter table); every other same-frequency stage is modeled
// as a matched, gain-only 2-port from its evaluated gain series and flagged for missing
// S11/S22. Mixers and multi-plane paths are refused: the cascade is same-frequency only.
struct RfBudgetMismatchOptions {
    double source_resistance_ohm = mismatch_analysis::kReferenceImpedanceOhm;
    double source_reactance_ohm = 0.0;
};

struct RfBudgetMismatchStage {
    std::string stage;
    std::string type;
    std::string part_number;
    std::string source;
    bool used_two_port_data = false;
    bool has_s11 = false;
    bool has_s22 = false;
    bool has_noise = false;
    double frequency_min_Hz = 0.0;
    double frequency_max_Hz = 0.0;
    std::string status;
};

struct RfBudgetMismatchResult {
    bool available = false;
    std::string unavailable_reason;
    std::string output;
    std::vector<RfBudgetMismatchStage> stages;
    mismatch_analysis::Result cascade;
    std::vector<std::string> warnings;
};

RfBudgetMismatchResult analyzeRfBudgetMismatch(const RfBudget &budget,
                                               const RfBudgetCascade &cascade,
                                               const RfBudgetReasonTable &reasons,
                                               const ComponentLibrary &library,
                                               const RfBudgetMismatchOptions &options = {});
