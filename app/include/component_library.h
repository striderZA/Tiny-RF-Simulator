#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class CircuitRuntime;
class GraphEditorActions;
class IComponentEngine;

struct DataFileRef {
    std::string type; // "s_parameters"
    std::string path; // relative or absolute path
};

struct ValidationIssue {
    std::string field; // empty = whole-definition issue (e.g. unknown type)
    std::string message;
};

// --- Library entry / data-file naming ---------------------------------------
// Keep only filesystem-safe characters for one path segment: [A-Za-z0-9-_ ],
// trimmed of surrounding spaces. Every other character (including separators
// and '.') is dropped, so the result can never traverse out of the directory
// it is joined to; `fallback` is returned when nothing survives. Used for the
// library JSON/directory names and for the name of a copied data file.
std::string sanitizePathSegment(const std::string &s, const std::string &fallback);

// Destination for a data file being copied into a library entry's directory:
// `dest_dir / name`, or nullopt when `name` is not a bare file name (the caller
// must then refuse the save instead of joining an escaping name). The
// component-authoring save path uses this for the picked S-param file
// (issue #120).
std::optional<std::filesystem::path> dataFileCopyDestination(const std::string &dest_dir,
                                                             const std::string &name);

// Where a definition was loaded from, recorded at scan/load time by
// ComponentLibrary. Deletion and editing are allowed only for the
// user-writable sources (Project, Global); Team and Built-in are read-only.
// Ordered from lowest to highest precedence.
enum class DefinitionSource { Extension, BuiltIn, Global, Team, Project };

const char *sourceName(DefinitionSource source);

struct ComponentDefinition {
    int schema_version;
    std::string type;        // "amplifier"
    std::string part_number; // "AM1143"
    std::string manufacturer;
    std::string description;
    nlohmann::json parameters;
    nlohmann::json test_conditions;
    std::string notes;
    std::string source_path;                            // filesystem path for diagnostics
    DefinitionSource source = DefinitionSource::Global; // set by loadFile/scan
    // True when an identical (type, part_number) definition was already
    // indexed from a higher-precedence root. Display-only: not serialized.
    bool shadowed = false;
    std::vector<DataFileRef> data_files;
    std::vector<ValidationIssue> issues;
};

enum class ComponentLibraryCreateStatus { Created, InvalidDefinition, AlreadyExists, IoError };

// Removal of a user-owned library entry from disk and the index. Team and
// Built-in rows are read-only; anything outside the caller's writable roots
// is refused before any file is touched.
enum class ComponentLibraryDeleteStatus { Deleted, NotDeletable, IoError };

struct ComponentLibraryDeleteResult {
    ComponentLibraryDeleteStatus status = ComponentLibraryDeleteStatus::IoError;
    std::string message; // refusal reason or IO error
};

struct ComponentLibraryCreateResult {
    ComponentLibraryCreateStatus status = ComponentLibraryCreateStatus::IoError;
    std::filesystem::path path;
    std::vector<ValidationIssue> issues;
    std::string message;
};

// Containment-checked absolute path of the first data_files entry of `data_type`, resolved
// against the directory of definition.source_path. Returns nullopt when source_path is empty,
// no entry matches, or the entry escapes that directory.
std::optional<std::filesystem::path> componentDataFilePath(const ComponentDefinition &definition,
                                                           std::string_view data_type);

class ComponentLibrary {
  public:
    void loadFile(const std::string &filepath, DefinitionSource source = DefinitionSource::Global);
    std::vector<const ComponentDefinition *> all() const;
    void scan(const std::string &directory, DefinitionSource source = DefinitionSource::Global);
    std::vector<const ComponentDefinition *> byType(const std::string &type) const;
    // Budget resolution: exact type, case-insensitive part, highest precedence only.
    // A same-source tie is ambiguous; candidates are sorted by source path.
    std::vector<const ComponentDefinition *>
    highestRankedMatches(const std::string &type, std::string_view part_number) const;
    // The winning definition for this row: a shadowed definition resolves to
    // the higher-precedence copy with the same (type, normalized part
    // number); a non-shadowed definition resolves to itself. Returns nullptr
    // only for a definition not in the index.
    const ComponentDefinition *winner(const ComponentDefinition &def) const;
    // `component_id` reuses an existing component id (in-place replacement); nullopt reserves
    // a fresh one from the runtime.
    IComponentEngine *instantiate(const ComponentDefinition &def, CircuitRuntime &runtime,
                                  GraphEditorActions &editor_actions,
                                  std::optional<int> component_id = std::nullopt);
    // Applies def's parameters and data files to `engine` exactly as instantiate() does, with the
    // same resolution, containment, and logging. It does not set the part number. Returns one
    // sentence per declared file that was rejected or did not load.
    std::vector<std::string> applyDefinition(const ComponentDefinition &def,
                                             IComponentEngine &engine) const;
    std::vector<ValidationIssue> validate(const std::string &type,
                                          const nlohmann::json &parameters) const;
    // Preflight measured files at the definition's final location; placement imports again.
    std::string validateMeasuredDsaFiles(const ComponentDefinition &def) const;
    void upsert(const ComponentDefinition &def);
    // Validates and atomically creates a new JSON-only user-library entry, then indexes it live.
    ComponentLibraryCreateResult createUserEntry(ComponentDefinition definition,
                                                 const std::filesystem::path &library_root);

    // Deletes a user-owned definition's data files and JSON from disk and drops it from the
    // index. `writable_roots` are absolute roots the caller vouches are user-writable (the
    // Project and Global library roots). Refuses with NotDeletable — deleting nothing — when
    // the definition's source is not Project or Global, its source_path is outside every
    // writable root, or any declared data file resolves outside the root containing its JSON.
    // IoError means the JSON could not be removed: the row stays for retry, but the data
    // files may already be gone (the JSON is the entry's identity on disk).
    ComponentLibraryDeleteResult
    removeEntry(const ComponentDefinition &def,
                const std::vector<std::filesystem::path> &writable_roots);

  private:
    // Appends `def` to m_definitions. When a (type, normalized part number)
    // match already exists, the entry with the lower-precedence
    // DefinitionSource is marked shadowed; the earliest same-source copy
    // stays the browser winner. Every insertion path routes through this.
    void insertShadowAware(ComponentDefinition &&def);
    std::vector<ComponentDefinition> m_definitions;
};
