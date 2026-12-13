// app/include/component_form_model.h
#pragma once

#include "component_library.h"
#include "component_type_registry.h"
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>

// One digital code's S-parameter file in the form. `file_name` is the entry as stored in the
// library JSON; `source_path` is a picked file not yet copied beside the JSON.
struct SparamStateRow {
    int code = 0;
    std::string file_name;
    std::string source_path;
};

// A picked file to copy beside the library JSON under `file_name`.
struct StagedSparamFile {
    std::string source_path;
    std::string file_name;
};

class ComponentFormModel {
  public:
    explicit ComponentFormModel(const ComponentTypeDescriptor &descriptor);

    void loadFrom(const ComponentDefinition &def);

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
    nlohmann::json parameter(const std::string &key) const;
    // Label the form shows for `field` given the current parameters, or nullopt
    // when the field does not apply to them, so the form hides it. Only the
    // ideal filter's cutoffs vary (issue #181): one "Cutoff" (fc_low_Hz) for
    // LPF/HPF, "Low Cutoff" and "High Cutoff" for BPF/BSF, and neither until a
    // filter type is chosen.
    std::optional<std::string> fieldLabel(const ParameterField &field) const;

    // Staged absolute path to a picked S-param file; copy-into-place happens
    // at save time (Task 6), not here.
    void setSparamSourcePath(const std::string &path) { m_sparam_source_path = path; }
    const std::string &sparamSourcePath() const { return m_sparam_source_path; }

    // Per-state S-parameter files ("sparam_states"). Rows keep their entry order. A new row takes
    // the lowest unused code. A picked file is staged on its row until save.
    const std::vector<SparamStateRow> &sparamStates() const { return m_sparam_states; }
    void addSparamState();
    void removeSparamState(std::size_t row);
    void setSparamStateCode(std::size_t row, int code);
    void setSparamStateSource(std::size_t row, const std::string &path);

    // Original source_path when editing an existing entry; empty for a new entry.
    void setSourcePath(const std::string &path) { m_source_path = path; }
    const std::string &sourcePath() const { return m_source_path; }
    // Assets attached to the definition before this edit.
    const std::vector<DataFileRef> &originalDataFiles() const { return m_original_data_files; }
    // Per-state file names the definition referenced before this edit.
    const std::vector<std::string> &originalSparamStateFiles() const {
        return m_original_sparam_state_files;
    }

    std::vector<ValidationIssue> validate(const ComponentLibrary &library) const;
    // `taken` reports a file name already on disk beside the library JSON. A per-state pick never
    // takes such a name, nor one the definition named before this edit (placed components still
    // load those, even for a removed or repicked row). A single pick may replace the entry's own
    // original data file in place, as before. Omitted, only those names count.
    using SparamFileNameTaken = std::function<bool(const std::string &file_name)>;
    ComponentDefinition buildDefinition(const SparamFileNameTaken &taken = {}) const;
    // Every picked file this save must copy beside the library JSON: the single S-parameter pick
    // and each per-state pick, each under its resolved library file name.
    std::vector<StagedSparamFile> stagedSparamFiles(const SparamFileNameTaken &taken = {}) const;

  private:
    struct SparamFileNames {
        std::string single;
        std::vector<std::string> rows;
    };
    SparamFileNames resolveSparamFileNames(const SparamFileNameTaken &taken) const;
    std::string stagedFileName(int code) const;

    const ComponentTypeDescriptor &m_descriptor;
    std::string m_part_number;
    std::string m_manufacturer;
    std::string m_description;
    std::string m_notes;
    std::string m_sparam_source_path;
    std::string m_source_path;
    nlohmann::json m_parameters = nlohmann::json::object();
    std::vector<DataFileRef> m_original_data_files;
    std::vector<SparamStateRow> m_sparam_states;
    std::vector<std::string> m_original_sparam_state_files;
};
