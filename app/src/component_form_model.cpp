// app/src/component_form_model.cpp
#include "component_form_model.h"
#include "component_provenance.h"
#include "component_registry.h"
#include "s_parameter_data.h"
#include <algorithm>
#include <filesystem>

namespace {
constexpr auto kSparams = "s_parameters";
constexpr auto kSparamPathKeys = {"sparam_filepath", "sparam_path"};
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
    m_source = def.source;
    m_original_data_files = def.data_files;
    m_parameters = def.parameters;
    m_test_conditions = def.test_conditions;
    m_sparam_source_path.clear();
    m_sparam_cleared = false;
}

void ComponentFormModel::carryDraftFrom(const ComponentFormModel &previous) {
    m_part_number = previous.m_part_number;
    m_manufacturer = previous.m_manufacturer;
    m_description = previous.m_description;
    m_notes = previous.m_notes;
    for (const auto &field : m_descriptor.fields) {
        const auto former = std::find_if(previous.m_descriptor.fields.begin(),
                                         previous.m_descriptor.fields.end(), [&](const auto &f) {
                                             return f.key == field.key && f.kind == field.kind &&
                                                    f.unit == field.unit;
                                         });
        if (former == previous.m_descriptor.fields.end())
            continue;
        const auto value = previous.m_parameters.find(field.key);
        if (value == previous.m_parameters.end())
            continue;
        if (field.kind == FieldKind::Number &&
            (!value->is_number() || value->get<double>() < field.min ||
             value->get<double>() > field.max))
            continue;
        if (field.kind == FieldKind::Enum &&
            (!value->is_string() ||
             std::find(field.enum_values.begin(), field.enum_values.end(),
                       value->get_ref<const std::string &>()) == field.enum_values.end()))
            continue;
        m_parameters[field.key] = *value;
    }
    if (m_descriptor.supports_sparam_file)
        m_sparam_source_path = previous.m_sparam_source_path;
}

std::filesystem::path ComponentFormModel::destinationPath(const std::filesystem::path &root) const {
    namespace fs = std::filesystem;
    if (m_source_path.empty() && root.empty())
        return {};
    std::error_code ec;
    auto destination =
        m_source_path.empty() ? fs::absolute(root, ec) : fs::absolute(m_source_path, ec);
    if (ec)
        return {};
    destination = destination.lexically_normal();
    if (m_source_path.empty()) {
        destination /= m_descriptor.type;
        destination /= sanitizePathSegment(m_manufacturer, "unknown");
        destination /= sanitizePathSegment(m_part_number, "component") + ".json";
    }
    return destination.make_preferred();
}

void ComponentFormModel::setSparamSourcePath(const std::string &path) {
    m_sparam_source_path = path;
    m_sparam_cleared = false;
}

void ComponentFormModel::clearSparamAttachment() {
    m_sparam_source_path.clear();
    m_sparam_cleared = true;
}

std::string ComponentFormModel::existingSparamPath() const {
    if (m_sparam_cleared)
        return {};
    for (const auto &file : m_original_data_files)
        if (file.type == kSparams)
            return file.path;
    for (const auto *key : kSparamPathKeys) {
        const auto path = m_parameters.find(key);
        if (path != m_parameters.end())
            return path->is_string() ? path->get<std::string>() : std::string{};
    }
    return {};
}

SparamAttachmentCheck ComponentFormModel::checkSparamAttachment() const {
    if (!m_descriptor.load_sparam_file)
        return {};
    std::string path = m_sparam_source_path;
    if (path.empty()) {
        const auto existing = existingSparamPath();
        if (existing.empty())
            return {};
        ComponentDefinition reference{};
        reference.source_path = m_source_path;
        reference.data_files = {{kSparams, existing}};
        const auto resolved = componentDataFilePath(reference, kSparams);
        if (!resolved)
            return {0, {}, "Existing S-parameter path is outside the part folder."};
        path = resolved->string();
    }

    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry registry(graph, view);
    auto &engine = *m_descriptor.create(registry, graph, 0);
    const bool accepted = m_descriptor.load_sparam_file(engine, path);
    SparamAttachmentCheck result;
    if (const auto *data = engine.sparamDataPtr()) {
        result.ports = data->numPorts();
        result.origin = touchstoneOriginLabel(data->origin());
        if (data->loaded())
            result.coverage = touchstoneCoverageText(data->fileInfo());
    }
    if (!accepted)
        result.error = result.ports ? "Port count is not supported for this type."
                                    : "Could not load the S-parameter file.";
    return result;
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
    def.test_conditions = m_test_conditions;
    def.source_path = m_source_path;
    def.source = m_source;
    const bool changing_attachment = m_sparam_cleared || !m_sparam_source_path.empty();
    if (changing_attachment) {
        for (const auto *key : kSparamPathKeys)
            def.parameters.erase(key);
        def.parameters.erase("sparam_mode");
        def.parameters.erase("sparam_fwd_idx");
    }
    if (!m_sparam_source_path.empty()) {
        // The data file is copied next to the destination JSON, so its name
        // must be as traversal-proof as the JSON name itself (issue #120): the
        // raw part number would otherwise carry '..' or a separator into the
        // copy destination.
        auto ext = std::filesystem::path(m_sparam_source_path).extension().string();
        def.data_files.push_back({kSparams, sanitizePathSegment(m_part_number, "component") + ext});
    }
    for (const auto &file : m_original_data_files)
        if (!changing_attachment || file.type != kSparams)
            def.data_files.push_back(file);
    return def;
}
