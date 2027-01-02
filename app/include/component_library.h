#pragma once

#include "touchstone_parser.h"

#include <cstdint>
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
    // Optional `data_files[].metadata` declaration parsed from the definition JSON. It is a
    // snapshot of the file header; `info`, parsed from the file at scan, is authoritative.
    std::optional<TouchstoneFileInfo> declared_metadata;
    // Parsed at loadFile/scan through the shared Touchstone reader. `loaded` stays false when
    // the file is missing, escapes the part folder, or is not readable S-parameter data.
    TouchstoneFileInfo info;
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

// Ensures `path` is an existing real directory (no symlink or Windows reparse-point
// component on its route), creating it when absent. A final component that is a symlink or
// junction is refused instead of followed. Used by library authoring and filter export before
// writing under a caller-selected library root.
bool ensureLibraryDirectory(const std::filesystem::path &path, std::string &error);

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
    std::string source_path; // filesystem path for diagnostics
    DefinitionSource source = DefinitionSource::Global;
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
    std::string message; // refusal or file errors, including partial deletion
};

bool partNumberMatches(std::string_view lhs, std::string_view rhs);
std::string libraryPartKey(const ComponentDefinition &definition);

// One logical (type, case-insensitive part number) identity. Definitions are
// sorted by descending scope, then path for display only. Pointers refer to the catalog.
struct LibraryPart {
    std::vector<const ComponentDefinition *> definitions;
    const ComponentDefinition *effective() const;
    std::string diagnostic(std::string_view type, std::string_view part_number) const;
};

struct RejectedComponentDefinition {
    DefinitionSource source;
    std::string path;
    std::string reason;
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

// The first `s_parameters` entry of a definition, or nullptr. Callers read `info` for the
// parsed band, port count, reference impedance, provenance, and header metadata.
const DataFileRef *sparamDataFile(const ComponentDefinition &definition);

// JSON object for one `data_files[]` entry, preserving any declared metadata snapshot. The
// scanner's parsed `info` is derived and never written into the definition.
nlohmann::json dataFileRefToJson(const DataFileRef &ref);

// Result of a single root scan; rejected file details are kept separately.
enum class LibraryScanStatus { Disabled, Missing, Empty, Invalid, Loaded };

class ComponentLibrary {
  public:
    ComponentLibrary();
    // Monotonic content generation shared by every library instance. It changes on construction
    // and whenever indexed definitions change, so caches that read library files (for example
    // the RF Budget mismatch analysis) can detect a rescan or edit without re-reading them.
    std::uint64_t revision() const { return m_revision; }
    void loadFile(const std::string &filepath, DefinitionSource source = DefinitionSource::Global);
    std::vector<const ComponentDefinition *> all() const;
    std::size_t definitionCount() const { return m_definitions.size(); }
    const std::vector<RejectedComponentDefinition> &rejectedDefinitions() const {
        return m_rejected_definitions;
    }
    LibraryScanStatus scan(const std::string &directory,
                           DefinitionSource source = DefinitionSource::Global);
    std::vector<const ComponentDefinition *> byType(const std::string &type) const;
    std::vector<LibraryPart> parts() const;
    LibraryPart findPart(std::string_view type, std::string_view part_number) const;
    // Highest scope only, retaining every top-rank candidate on a tie.
    std::vector<const ComponentDefinition *>
    highestRankedMatches(const std::string &type, std::string_view part_number) const;
    // `component_id` reuses an existing component id (in-place replacement); nullopt reserves
    // a fresh one from the runtime. If requested, diagnostics contains the refusal reason
    // on failure, or nonfatal file diagnostics on success.
    IComponentEngine *instantiate(const ComponentDefinition &def, CircuitRuntime &runtime,
                                  GraphEditorActions &editor_actions,
                                  std::optional<int> component_id = std::nullopt,
                                  std::vector<std::string> *diagnostics = nullptr);
    // Applies def's parameters and data files to `engine` exactly as instantiate() does, with the
    // same resolution, containment, and logging. It does not set the part number. Returns one
    // sentence per declared file that was rejected or did not load. Unsupported attachments
    // are ignored, not failed loads; their notices go only to `ignored_files` when requested.
    std::vector<std::string>
    applyDefinition(const ComponentDefinition &def, IComponentEngine &engine,
                    std::vector<std::string> *ignored_files = nullptr) const;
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
    void indexDefinition(ComponentDefinition def);
    void touchRevision();
    std::vector<ComponentDefinition> m_definitions;
    std::vector<RejectedComponentDefinition> m_rejected_definitions;
    std::uint64_t m_revision = 0;
};
