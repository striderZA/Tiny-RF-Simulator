// app/include/component_form_model.h
#pragma once

#include "component_library.h"
#include "component_type_registry.h"
#include <nlohmann/json.hpp>
#include <optional>
#include <string>

struct SparamAttachmentCheck {
    int ports = 0;
    std::string origin;
    // Points, band, ports and reference impedance of the readable file.
    std::string coverage;
    std::string error;
};

class ComponentFormModel {
  public:
    explicit ComponentFormModel(const ComponentTypeDescriptor &descriptor);

    void loadFrom(const ComponentDefinition &def);
    void carryDraftFrom(const ComponentFormModel &previous);
    std::filesystem::path destinationPath(const std::filesystem::path &root) const;

    const ComponentTypeDescriptor &descriptor() const { return m_descriptor; }

    void setPartNumber(const std::string &v) { m_part_number = v; }
    const std::string &partNumber() const { return m_part_number; }
    void setManufacturer(const std::string &v) { m_manufacturer = v; }
    const std::string &manufacturer() const { return m_manufacturer; }
    void setDescription(const std::string &v) { m_description = v; }
    const std::string &description() const { return m_description; }
    void setNotes(const std::string &v) { m_notes = v; }
    const std::string &notes() const { return m_notes; }

    void setParameter(const std::string &key, const nlohmann::json &value);
    void clearParameter(const std::string &key) { m_parameters.erase(key); }
    nlohmann::json parameter(const std::string &key) const;
    // Label the form shows for `field` given the current parameters, or nullopt
    // when the field does not apply to them, so the form hides it. Only the
    // ideal filter's cutoffs vary (issue #181): one "Cutoff" (fc_low_Hz) for
    // LPF/HPF, "Low Cutoff" and "High Cutoff" for BPF/BSF, and neither until a
    // filter type is chosen.
    std::optional<std::string> fieldLabel(const ParameterField &field) const;

    // A staged pick replaces the library reference on Save; Clear removes the reference,
    // not the asset on disk. Keep the original references for collision checks.
    void setSparamSourcePath(const std::string &path);
    void clearSparamAttachment();
    const std::string &sparamSourcePath() const { return m_sparam_source_path; }
    std::string existingSparamPath() const;
    SparamAttachmentCheck checkSparamAttachment() const;

    // Original source_path when editing an existing entry; empty for a new entry.
    void setSourcePath(const std::string &path) { m_source_path = path; }
    const std::string &sourcePath() const { return m_source_path; }
    // Assets attached to the definition before this edit.
    const std::vector<DataFileRef> &originalDataFiles() const { return m_original_data_files; }

    std::vector<ValidationIssue> validate(const ComponentLibrary &library) const;
    ComponentDefinition buildDefinition() const;

  private:
    const ComponentTypeDescriptor &m_descriptor;
    std::string m_part_number;
    std::string m_manufacturer;
    std::string m_description;
    std::string m_notes;
    std::string m_sparam_source_path;
    bool m_sparam_cleared = false;
    std::string m_source_path;
    DefinitionSource m_source = DefinitionSource::Global;
    nlohmann::json m_parameters = nlohmann::json::object();
    nlohmann::json m_test_conditions;
    std::vector<DataFileRef> m_original_data_files;
};
