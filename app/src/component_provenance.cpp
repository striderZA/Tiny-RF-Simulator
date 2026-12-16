#include "component_provenance.h"

#include "amplifier_engine.h"
#include "digital_step_attenuator_engine.h"
#include "s21_profile_engine.h"
#include "s_parameter_data.h"
#include <filesystem>

namespace {

std::string filename(const std::string &path) {
    return std::filesystem::path(path).filename().string();
}

} // namespace

const char *touchstoneOriginLabel(TouchstoneOrigin origin) {
    switch (origin) {
    case TouchstoneOrigin::SyntheticPlaceholder:
        return "Synthetic placeholder";
    case TouchstoneOrigin::Measured:
        return "Measured data (file declaration)";
    case TouchstoneOrigin::Sourced:
        return "Sourced data (file declaration)";
    case TouchstoneOrigin::Calculated:
        return "Calculated data (file declaration)";
    case TouchstoneOrigin::Undeclared:
        return "Source not declared";
    }
    return "Source not declared";
}

namespace {

bool compatiblePorts(std::string_view type, int ports) {
    if (type == "splitter" || type == "combiner")
        return ports == 3;
    if (type == "splitter_1to4" || type == "combiner_4to1")
        return ports == 5;
    return ports >= 2;
}

void appendInterceptSources(ComponentProvenance &result, const AmplifierEngine &amp) {
    const auto *legacy = amp.ampData();
    const bool legacy_ip3 = legacy && (legacy->oip3 || legacy->iip3);
    const bool block_selected = amp.ampfBlockSelected();
    if (!amp.ampFilepath().empty()) {
        const char *detail = !amp.enableNonlinear() ? "Nonlinear model disabled."
                             : block_selected       ? "Not used while an amp-f block is active."
                             : legacy_ip3           ? "Provides IP3 to the nonlinear model."
                                                    : "Uses scalar OIP3.";
        result.sources.push_back({!legacy      ? "Missing or unreadable data"
                                  : legacy_ip3 ? "Source not declared"
                                               : "No IP3 data",
                                  filename(amp.ampFilepath()), detail, amp.ampFilepath()});
    }
    if (!amp.ampfFilepath().empty()) {
        const char *detail = !amp.enableNonlinear() ? "Nonlinear model disabled."
                             : block_selected
                                 ? "Uses the selected block; missing values use scalar intercepts."
                             : legacy_ip3 ? "Uses AMP IP3 and scalar OIP2."
                                          : "Uses scalar OIP3 and OIP2.";
        result.sources.push_back({block_selected     ? "Source not declared"
                                  : amp.ampfLoaded() ? "No matching amp-f block"
                                                     : "Missing or unreadable data",
                                  filename(amp.ampfFilepath()), detail, amp.ampfFilepath()});
    }
}

} // namespace

ComponentProvenance componentProvenance(const IComponentEngine &engine) {
    ComponentProvenance result{"Idealized model", {}};
    if (const auto *dsa = dynamic_cast<const DigitalStepAttenuatorEngine *>(&engine);
        dsa && dsa->sparamMode()) {
        result.model = "Measured DSA state model";
        const auto code = std::to_string(dsa->code());
        if (const auto *data = dsa->sparamDataPtr()) {
            result.sources.push_back({touchstoneOriginLabel(data->origin()),
                                      filename(dsa->selectedSourcePath()),
                                      "Hardware code " + code +
                                          "; project asset SHA-256: " + data->fileSha256() +
                                          ". Filename is import provenance only.",
                                      {}});
        } else {
            result.sources.push_back(
                {"Unavailable", {}, "Unmapped measured DSA code " + code + ".", {}});
        }
        return result;
    }
    const auto &path = engine.sparamFilepath();
    const auto *data = engine.sparamDataPtr();
    if (!path.empty() || engine.sparamMode()) {
        if (!data) {
            result.sources.push_back(
                {path.empty() ? "No data file selected" : "Missing or unreadable data",
                 filename(path), "S-parameters are not used.", path});
        } else if (!compatiblePorts(engine.type_name(), data->numPorts())) {
            result.sources.push_back({touchstoneOriginLabel(data->origin()), filename(path),
                                      "Incompatible port count; S-parameters are not used.", path});
        } else {
            const bool active = engine.sparamMode();
            if (active)
                result.model = "S-parameter model";
            result.sources.push_back({touchstoneOriginLabel(data->origin()), filename(path),
                                      active ? "Uses this file for the S-parameter response."
                                             : "Loaded but not used in the current mode.",
                                      path});
        }
    } else if (const auto *profile = dynamic_cast<const S21ProfileEngine *>(&engine)) {
        if (profile->hasTable()) {
            result.model = "S21 profile model";
            result.sources.push_back({"User-defined gain profile", {}, {}, {}});
        } else {
            result.model = "Unity pass-through";
            result.sources.push_back({"No S21 gain points", {}, {}, {}});
        }
    }
    if (const auto *amp = dynamic_cast<const AmplifierEngine *>(&engine))
        appendInterceptSources(result, *amp);
    return result;
}
