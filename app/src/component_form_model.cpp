// app/src/component_form_model.cpp
#include "component_form_model.h"
#include <filesystem>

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
    m_source = def.source;
    m_original_data_files = def.data_files;
    m_parameters = def.parameters;
}

void ComponentFormModel::setParameter(const std::string &key, const nlohmann::json &value) {
    m_parameters[key] = value;
}

nlohmann::json ComponentFormModel::parameter(const std::string &key) const {
    if (m_parameters.contains(key))
        return m_parameters[key];
    return nlohmann::json();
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
    auto issues = library.validate(m_descriptor.type, m_parameters);
    if (m_part_number.empty())
        issues.push_back({"part_number", "Part number is required"});
    return issues;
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
    def.source = m_source;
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
