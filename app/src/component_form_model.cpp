// app/src/component_form_model.cpp
#include "component_form_model.h"
#include "component_params.h"
#include <filesystem>

namespace {
// Lowest code in 0..65535 not already used by a row, so a new row never duplicates one.
int lowestUnusedCode(const std::vector<SparamStateRow> &rows) {
    for (int code = 0; code <= 65535; ++code) {
        bool used = false;
        for (const auto &row : rows)
            used = used || row.code == code;
        if (!used)
            return code;
    }
    return 0;
}
} // namespace

ComponentFormModel::ComponentFormModel(const ComponentTypeDescriptor &descriptor)
    : m_descriptor(descriptor) {
    for (const auto &field : descriptor.fields) {
        if (!field.default_value.is_null())
            m_parameters[field.key] = field.default_value;
    }
}

void ComponentFormModel::loadFrom(const ComponentDefinition &def) {
    m_part_number = def.part_number;
    m_manufacturer = def.manufacturer;
    m_description = def.description;
    m_notes = def.notes;
    m_source_path = def.source_path;
    m_original_data_files = def.data_files;
    nlohmann::json original_params = def.parameters;
    for (PathParameterSlot slot : pathParameterSlots(original_params))
        if (slot.state_entry)
            m_original_sparam_state_files.push_back(slot.value->get<std::string>());
    m_parameters = def.parameters;
    m_sparam_states.clear();
    m_parameters.erase("sparam_states"); // rebuilt from m_sparam_states by buildDefinition()
    if (def.parameters.contains("sparam_states") && def.parameters["sparam_states"].is_array()) {
        for (const auto &state : def.parameters["sparam_states"]) {
            if (!state.is_object() || !state.contains("code") ||
                !state["code"].is_number_integer() || !state.contains("sparam_filepath") ||
                !state["sparam_filepath"].is_string())
                continue;
            SparamStateRow row;
            row.code = state["code"].get<int>();
            row.file_name = state["sparam_filepath"].get<std::string>();
            m_sparam_states.push_back(std::move(row));
        }
    }
}

void ComponentFormModel::setParameter(const std::string &key, const nlohmann::json &value) {
    m_parameters[key] = value;
}

nlohmann::json ComponentFormModel::parameter(const std::string &key) const {
    if (m_parameters.contains(key))
        return m_parameters[key];
    return nlohmann::json();
}

void ComponentFormModel::addSparamState() {
    SparamStateRow row;
    row.code = lowestUnusedCode(m_sparam_states);
    m_sparam_states.push_back(std::move(row));
}

void ComponentFormModel::removeSparamState(std::size_t row) {
    if (row < m_sparam_states.size())
        m_sparam_states.erase(m_sparam_states.begin() + static_cast<std::ptrdiff_t>(row));
}

void ComponentFormModel::setSparamStateCode(std::size_t row, int code) {
    if (row < m_sparam_states.size())
        m_sparam_states[row].code = code;
}

void ComponentFormModel::setSparamStateSource(std::size_t row, const std::string &path) {
    if (row < m_sparam_states.size())
        m_sparam_states[row].source_path = path;
}

std::optional<std::string> ComponentFormModel::fieldLabel(const ParameterField &field) const {
    if (m_descriptor.type != "filter" || (field.key != "fc_low_Hz" && field.key != "fc_high_Hz"))
        return field.label;
    // IdealFilterEngine reads the cutoffs per filter type, so show only those
    // the chosen type uses, as the inspector does.
    const auto filter_type = parameter("filter_type");
    const std::string type = filter_type.is_string() ? filter_type.get<std::string>() : "";
    if (type == "LPF" || type == "HPF") {
        if (field.key == "fc_low_Hz")
            return std::string("Cutoff");
        return std::nullopt;
    }
    if (type == "BPF" || type == "BSF")
        return field.label;
    return std::nullopt;
}

std::vector<ValidationIssue> ComponentFormModel::validate(const ComponentLibrary &library) const {
    // Validated on the built parameters so the per-state rows get the library's shape checks.
    auto issues = library.validate(m_descriptor.type, buildDefinition().parameters);
    if (m_part_number.empty())
        issues.push_back({"part_number", "Part number is required"});
    return issues;
}

std::string ComponentFormModel::stagedFileName(int code) const {
    // The copy sits beside the library JSON, so its name must be as traversal-proof as the JSON
    // name (issue #120): the raw part number would carry '..' or a separator into it.
    return sanitizePathSegment(m_part_number, "component") + "_" + std::to_string(code);
}

std::vector<StagedSparamFile> ComponentFormModel::stagedSparamFiles() const {
    std::vector<StagedSparamFile> staged;
    if (!m_sparam_source_path.empty()) {
        auto ext = std::filesystem::path(m_sparam_source_path).extension().string();
        staged.push_back(
            {m_sparam_source_path, sanitizePathSegment(m_part_number, "component") + ext});
    }
    for (const auto &row : m_sparam_states) {
        if (row.source_path.empty())
            continue;
        auto ext = std::filesystem::path(row.source_path).extension().string();
        staged.push_back({row.source_path, stagedFileName(row.code) + ext});
    }
    return staged;
}

ComponentDefinition ComponentFormModel::buildDefinition() const {
    ComponentDefinition def;
    def.schema_version = 2;
    def.type = m_descriptor.type;
    def.part_number = m_part_number;
    def.manufacturer = m_manufacturer;
    def.description = m_description;
    def.notes = m_notes;
    def.parameters = m_parameters;
    def.source_path = m_source_path;
    if (!m_sparam_states.empty()) {
        // An empty list is the legacy ideal path, so the key is written only when a row exists.
        nlohmann::json states = nlohmann::json::array();
        for (const auto &row : m_sparam_states) {
            std::string file_name = row.file_name;
            if (!row.source_path.empty()) {
                auto ext = std::filesystem::path(row.source_path).extension().string();
                file_name = stagedFileName(row.code) + ext;
            }
            states.push_back({{"code", row.code}, {"sparam_filepath", file_name}});
        }
        def.parameters["sparam_states"] = std::move(states);
    }
    if (!m_sparam_source_path.empty()) {
        // The data file is copied next to the destination JSON, so its name
        // must be as traversal-proof as the JSON name itself (issue #120): the
        // raw part number would otherwise carry '..' or a separator into the
        // copy destination.
        auto ext = std::filesystem::path(m_sparam_source_path).extension().string();
        def.data_files.push_back(
            {"s_parameters", sanitizePathSegment(m_part_number, "component") + ext});
    } else if (!m_original_data_files.empty()) {
        def.data_files = m_original_data_files;
    }
    return def;
}
