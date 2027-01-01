#pragma once

#include "frequency_plan_widget.h"

#include <nlohmann/json_fwd.hpp>
#include <string>

// Optional project section for the Frequency Planner panel and its phase-noise
// section. The section stores the planner inputs (including the candidate-search
// sweep) and the phase-noise mask, blockers, integration band, and spot offset.
// The phase-noise carrier and channel bandwidth remain derived from the planner
// LO and IF bandwidth, so they are not serialized.
//
// Format 1 is the current schema. A malformed section, field, or unsupported
// format falls back to the default value for that field and reports a
// diagnostic; it never aborts project restoration.

// True when every persisted planner and phase-noise input equals its default,
// so the section can be omitted from the project document.
bool frequencyPlanInputsAreDefault(const FrequencyPlanWidget::Inputs &inputs);

nlohmann::json frequencyPlanInputsToJson(const FrequencyPlanWidget::Inputs &inputs);

// Restores the section. Missing fields keep their defaults; malformed fields
// keep their defaults and append a diagnostic to |diagnostic| when provided.
FrequencyPlanWidget::Inputs frequencyPlanInputsFromJson(const nlohmann::json &value,
                                                        std::string *diagnostic = nullptr);
