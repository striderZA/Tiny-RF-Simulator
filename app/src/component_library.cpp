#include "component_library.h"
#include "amplifier_engine.h"
#include "component_params.h"
#include "component_type_registry.h"
#include "digital_step_attenuator_engine.h"
#include "logging_core.h"
#include "s_parameter_data.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "amplifier_engine.h"
#include "circuit_runtime.h"
#include "component_interface.h"
#include "graph_editor_actions.h"
#include <fstream>

namespace {

namespace fs = std::filesystem;

std::atomic<std::uint64_t> g_libraryRevision{0};
std::uint64_t nextLibraryRevision() {
    return g_libraryRevision.fetch_add(1, std::memory_order_relaxed) + 1;
}

// --- Data-file path containment (S1) ----------------------------------------
// Mirrors extension_manifest.cpp's resolveWithinRoot discipline: a library
// data-file path is only honored if its canonical form stays inside the
// library JSON file's directory. Absolute paths outside it, '..' traversal,
// and unresolvable paths are skipped instead of reading arbitrary files.

bool containsParentTraversal(const fs::path &path) {
    for (const auto &part : path) {
        if (part == "..")
            return true;
    }
    return false;
}

// Resolve a data-file path from a library definition against the library JSON
// file's directory. Returns the canonical path on success, or nullopt when the
// entry must be skipped.
std::optional<fs::path> resolveDataFilePath(const fs::path &json_dir, const std::string &input) {
    const fs::path p(input);
    if (p.empty())
        return std::nullopt;
    if (containsParentTraversal(p))
        return std::nullopt;

    const fs::path candidate = p.is_absolute() ? p : (json_dir / p);
    if (!pathWithinRoot(json_dir, candidate))
        return std::nullopt;

    std::error_code ec;
    const fs::path resolved = fs::weakly_canonical(candidate, ec);
    if (ec)
        return std::nullopt;
    return resolved;
}

// True only for a bare file name that cannot escape the directory it is joined
// to: non-empty, no '/' or '\' (rejected on both platforms so a library
// authored on one is safe on the other), no drive/root prefix and no "."/".."
// component. Deliberately stricter than resolveDataFilePath(), which also
// honors contained subdirectory paths — a *copied* file has no reason to name
// one.
bool isSafeDataFileName(const std::string &path) {
    if (path.empty())
        return false;
    if (path.find('/') != std::string::npos || path.find('\\') != std::string::npos)
        return false;
    const fs::path p(path);
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory() || p.has_parent_path())
        return false;
    for (const auto &part : p) {
        if (part == "." || part == "..")
            return false;
    }
    return !p.filename().empty();
}

// --- Ideal filter cutoffs (issue #181) ---------------------------------------
// The filter's two cutoff fields are each optional in the schema, but
// IdealFilterEngine reads them per filter type: LPF/HPF use fc_low_Hz as their
// single cutoff, BPF/BSF the fc_low_Hz..fc_high_Hz band. A definition must
// carry the cutoffs its type uses, or deserialize() silently keeps the engine's
// constructor defaults. Labels match what the authoring form shows per type.
void appendFilterCutoffIssues(const nlohmann::json &parameters,
                              std::vector<ValidationIssue> &issues) {
    if (!parameters.contains("filter_type") || !parameters["filter_type"].is_string())
        return; // reported by the per-field checks
    const std::string filter_type = parameters["filter_type"].get<std::string>();
    const bool has_low = parameters.contains("fc_low_Hz");
    const bool has_high = parameters.contains("fc_high_Hz");
    if (filter_type == "LPF" || filter_type == "HPF") {
        if (!has_low)
            issues.push_back({"fc_low_Hz", "'Cutoff' is required"});
        return;
    }
    if (filter_type != "BPF" && filter_type != "BSF")
        return; // an unknown filter type is reported by the per-field checks
    if (!has_low)
        issues.push_back({"fc_low_Hz", "'Low Cutoff' is required"});
    if (!has_high)
        issues.push_back({"fc_high_Hz", "'High Cutoff' is required"});
    if (has_low && has_high && parameters["fc_low_Hz"].is_number() &&
        parameters["fc_high_Hz"].is_number() &&
        parameters["fc_low_Hz"].get<double>() >= parameters["fc_high_Hz"].get<double>())
        issues.push_back({"fc_high_Hz", "'High Cutoff' must be greater than 'Low Cutoff'"});
}

std::string normalizedPartNumber(std::string_view part_number) {
    std::string normalized;
    normalized.reserve(part_number.size());
    for (const unsigned char character : part_number)
        normalized.push_back(static_cast<char>(std::tolower(character)));
    return normalized;
}

std::string partNumberFileSegment(std::string_view normalized_part_number) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string segment = "part-";
    if (normalized_part_number.size() <= (segment.max_size() - segment.size()) / 3)
        segment.reserve(segment.size() + normalized_part_number.size() * 3);
    for (const unsigned char character : normalized_part_number) {
        if ((character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') ||
            character == '-' || character == '_') {
            segment.push_back(static_cast<char>(character));
        } else {
            segment.push_back('~');
            segment.push_back(kHex[character >> 4]);
            segment.push_back(kHex[character & 0x0f]);
        }
    }
    return segment;
}

bool isUnsafeLibraryDirectory(const fs::path &path, const fs::file_status &status) {
    if (fs::is_symlink(status))
        return true;

    // Check every prefix: a final-component-only check follows POSIX symlink ancestors, while
    // Windows junctions can appear as ordinary directories.
    const auto isUnsafePrefix = [](const fs::path &prefix) {
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(prefix.c_str());
        return attributes == INVALID_FILE_ATTRIBUTES ||
               (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
               (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
        std::error_code ec;
        const fs::file_status prefix_status = fs::symlink_status(prefix, ec);
        return ec || fs::is_symlink(prefix_status) || !fs::is_directory(prefix_status);
#endif
    };

    fs::path prefix = path.root_path();
    if (prefix.empty() || isUnsafePrefix(prefix))
        return true;
    for (const auto &component : path.relative_path()) {
        prefix /= component;
        if (prefix == path) {
#ifdef _WIN32
            if (isUnsafePrefix(prefix))
                return true;
#endif
            continue;
        }
        if (isUnsafePrefix(prefix))
            return true;
    }
    return false;
}

bool ensureLibraryDirectory(const fs::path &path, std::string &error) {
    if (path.empty()) {
        error = "component library directory is empty";
        return false;
    }

    std::error_code ec;
    fs::file_status status = fs::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory ||
        (!ec && status.type() == fs::file_type::not_found)) {
        ec.clear();
        const fs::path parent = path.parent_path();
        const fs::file_status parent_status = fs::symlink_status(parent, ec);
        if (ec || isUnsafeLibraryDirectory(parent, parent_status) ||
            !fs::is_directory(parent_status)) {
            error = "component library parent is not a real directory: " + parent.string();
            return false;
        }
        ec.clear();
        fs::create_directory(path, ec);
        if (ec && ec != std::errc::file_exists) {
            error = "could not create component library directory: " + ec.message();
            return false;
        }
        ec.clear();
        status = fs::symlink_status(path, ec);
    }
    if (ec) {
        error = "could not inspect component library directory: " + ec.message();
        return false;
    }
    if (isUnsafeLibraryDirectory(path, status) || !fs::is_directory(status)) {
        error = "component library path is not a real directory: " + path.string();
        return false;
    }
    return true;
}

// Parses the optional JSON `data_files[].metadata` snapshot. The block must carry every core
// field; a malformed block is logged and ignored so a definition still loads.
std::optional<TouchstoneFileInfo> parseDeclaredMetadata(const nlohmann::json &metadata,
                                                        const std::string &filepath,
                                                        std::size_t index) {
    const auto ignored = [&](const char *reason) -> std::optional<TouchstoneFileInfo> {
        LOG_WARN("ComponentLibrary: ignoring data_files[%zu].metadata in %s: %s", index,
                 filepath.c_str(), reason);
        return std::nullopt;
    };
    if (!metadata.is_object())
        return ignored("metadata must be an object");
    const auto positiveInteger = [](const nlohmann::json &value, long long &out) {
        if (!value.is_number())
            return false;
        const double raw = value.get<double>();
        if (!std::isfinite(raw) || raw < 1.0 ||
            raw > static_cast<double>(std::numeric_limits<int>::max()) || std::trunc(raw) != raw)
            return false;
        out = static_cast<long long>(raw);
        return true;
    };
    const auto range = metadata.find("frequency_range_Hz");
    const auto ports = metadata.find("num_ports");
    const auto reference = metadata.find("reference_impedance_ohm");
    const auto provenance = metadata.find("provenance");
    const auto points = metadata.find("points");
    if (range == metadata.end() || !range->is_array() || range->size() != 2 ||
        !(*range)[0].is_number() || !(*range)[1].is_number())
        return ignored("frequency_range_Hz must be [min, max] in Hz");
    long long port_count = 0;
    if (ports == metadata.end() || !positiveInteger(*ports, port_count))
        return ignored("num_ports must be a positive integer");
    if (reference == metadata.end() || !reference->is_number() || reference->get<double>() <= 0.0)
        return ignored("reference_impedance_ohm must be positive");
    if (provenance == metadata.end() || !provenance->is_string() ||
        !parseTouchstoneOriginName(provenance->get_ref<const std::string &>()))
        return ignored("provenance must name a supported declaration");
    long long point_count = 0;
    if (points == metadata.end() || !positiveInteger(*points, point_count))
        return ignored("points must be a positive integer");
    const double min_Hz = (*range)[0].get<double>();
    const double max_Hz = (*range)[1].get<double>();
    if (!std::isfinite(min_Hz) || !std::isfinite(max_Hz) || min_Hz < 0.0 || max_Hz < min_Hz)
        return ignored("frequency_range_Hz is not an ordered non-negative band");
    TouchstoneFileInfo info;
    info.loaded = true;
    info.num_ports = static_cast<int>(port_count);
    info.reference_impedance_ohm = reference->get<double>();
    info.frequency_min_Hz = min_Hz;
    info.frequency_max_Hz = max_Hz;
    info.point_count = static_cast<std::size_t>(point_count);
    info.origin = *parseTouchstoneOriginName(provenance->get_ref<const std::string &>());
    const auto headerString = [&](const char *key) {
        const auto found = metadata.find(key);
        return found != metadata.end() && found->is_string() ? found->get<std::string>()
                                                             : std::string{};
    };
    info.header.instrument = headerString("instrument");
    info.header.device = headerString("device");
    info.header.description = headerString("description");
    info.header.capture_date = headerString("capture_date");
    return info;
}

void compareDeclaredMetadata(const TouchstoneFileInfo &declared, const TouchstoneFileInfo &parsed,
                             const std::string &filepath, const std::string &path) {
    constexpr double kTolerance = 1e-9;
    const auto close = [](double left, double right) {
        return std::abs(left - right) <=
               kTolerance * std::max({1.0, std::abs(left), std::abs(right)});
    };
    const bool differs = declared.num_ports != parsed.num_ports ||
                         !close(declared.reference_impedance_ohm, parsed.reference_impedance_ohm) ||
                         declared.point_count != parsed.point_count ||
                         declared.origin != parsed.origin ||
                         !close(declared.frequency_min_Hz, parsed.frequency_min_Hz) ||
                         !close(declared.frequency_max_Hz, parsed.frequency_max_Hz);
    if (differs)
        LOG_WARN("ComponentLibrary: metadata for '%s' in %s differs from the data file header, "
                 "which wins",
                 path.c_str(), filepath.c_str());
}

void inspectSparamFile(DataFileRef &ref, const fs::path &json_dir, const std::string &filepath) {
    if (ref.type != "s_parameters")
        return;
    const auto resolved = resolveDataFilePath(json_dir, ref.path);
    if (!resolved)
        return;
    std::error_code status_ec;
    if (!fs::is_regular_file(*resolved, status_ec))
        return;
    SParameterData data;
    if (!data.load(resolved->string()))
        return;
    ref.info = data.fileInfo();
    if (ref.declared_metadata)
        compareDeclaredMetadata(*ref.declared_metadata, ref.info, filepath, ref.path);
}

} // namespace

std::optional<fs::path> componentDataFilePath(const ComponentDefinition &definition,
                                              std::string_view data_type) {
    if (definition.source_path.empty())
        return std::nullopt;
    const fs::path json_dir = fs::path(definition.source_path).parent_path();
    for (const DataFileRef &ref : definition.data_files) {
        if (ref.type == data_type)
            return resolveDataFilePath(json_dir, ref.path); // first matching entry decides
    }
    return std::nullopt;
}

const DataFileRef *sparamDataFile(const ComponentDefinition &definition) {
    for (const DataFileRef &ref : definition.data_files) {
        if (ref.type == "s_parameters")
            return &ref;
    }
    return nullptr;
}

nlohmann::json dataFileRefToJson(const DataFileRef &ref) {
    nlohmann::json json{{"type", ref.type}, {"path", ref.path}};
    if (!ref.declared_metadata || !ref.declared_metadata->loaded)
        return json;
    const TouchstoneFileInfo &info = *ref.declared_metadata;
    nlohmann::json metadata{{"frequency_range_Hz",
                             nlohmann::json::array({info.frequency_min_Hz, info.frequency_max_Hz})},
                            {"num_ports", info.num_ports},
                            {"reference_impedance_ohm", info.reference_impedance_ohm},
                            {"provenance", touchstoneOriginName(info.origin)},
                            {"points", info.point_count}};
    if (!info.header.instrument.empty())
        metadata["instrument"] = info.header.instrument;
    if (!info.header.device.empty())
        metadata["device"] = info.header.device;
    if (!info.header.description.empty())
        metadata["description"] = info.header.description;
    if (!info.header.capture_date.empty())
        metadata["capture_date"] = info.header.capture_date;
    json["metadata"] = std::move(metadata);
    return json;
}

std::string sanitizePathSegment(const std::string &s, const std::string &fallback) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ' ')
            out.push_back(c);
    }
    size_t start = out.find_first_not_of(' ');
    if (start == std::string::npos)
        return fallback;
    size_t end = out.find_last_not_of(' ');
    out = out.substr(start, end - start + 1);
    return out.empty() ? fallback : out;
}

std::optional<std::filesystem::path> dataFileCopyDestination(const std::string &dest_dir,
                                                             const std::string &name) {
    if (dest_dir.empty() || !isSafeDataFileName(name))
        return std::nullopt;
    return std::filesystem::path(dest_dir) / name;
}

std::vector<ValidationIssue> ComponentLibrary::validate(const std::string &type,
                                                        const nlohmann::json &parameters) const {
    std::vector<ValidationIssue> issues;
    const auto *descriptor = ComponentTypeRegistry::instance().find(type);
    if (!descriptor) {
        issues.push_back({"", "Unknown component type '" + type + "'"});
        return issues;
    }
    for (const auto &field : descriptor->fields) {
        bool present = parameters.contains(field.key);
        if (!present) {
            if (field.required)
                issues.push_back({field.key, "'" + field.label + "' is required"});
            continue;
        }
        const auto &v = parameters[field.key];
        switch (field.kind) {
        case FieldKind::Number: {
            if (!v.is_number()) {
                issues.push_back({field.key, "'" + field.label + "' must be a number"});
                break;
            }
            double d = v.get<double>();
            if (d < field.min || d > field.max) {
                issues.push_back({field.key, "'" + field.label + "' must be between " +
                                                 std::to_string(field.min) + " and " +
                                                 std::to_string(field.max)});
            }
            break;
        }
        case FieldKind::String:
        case FieldKind::FilePath:
            if (!v.is_string())
                issues.push_back({field.key, "'" + field.label + "' must be text"});
            break;
        case FieldKind::Bool:
            if (!v.is_boolean())
                issues.push_back({field.key, "'" + field.label + "' must be true/false"});
            break;
        case FieldKind::Enum: {
            if (!v.is_string()) {
                issues.push_back({field.key, "'" + field.label + "' must be text"});
                break;
            }
            std::string s = v.get<std::string>();
            bool valid = false;
            for (const auto &ev : field.enum_values)
                if (ev == s)
                    valid = true;
            if (!valid)
                issues.push_back(
                    {field.key, "'" + field.label + "' has an invalid value '" + s + "'"});
            break;
        }
        }
    }
    if (type == "filter")
        appendFilterCutoffIssues(parameters, issues);
    if (type == "digital_step_attenuator" && parameters.contains("sparam_states")) {
        const auto &rows = parameters["sparam_states"];
        const auto bits = parameters.find("bit_depth");
        if (!rows.is_array() || rows.empty() || bits == parameters.end() || !bits->is_number() ||
            bits->get<double>() < 1 || bits->get<double>() > 16 ||
            std::trunc(bits->get<double>()) != bits->get<double>()) {
            issues.push_back(
                {"sparam_states", "Measured states need a nonempty list and integer bit depth"});
        } else {
            const int limit = 1 << bits->get<int>();
            std::set<int> seen;
            for (const auto &row : rows) {
                if (!row.is_object() || !row.contains("code") || !row["code"].is_number() ||
                    !row.contains("file") || !row["file"].is_string() || row["file"] == "") {
                    issues.push_back(
                        {"sparam_states", "Each measured state needs a code and .s2p file"});
                    continue;
                }
                const auto code = row["code"].get<double>();
                if (code < 0 || code >= limit || code != std::trunc(code) ||
                    !seen.insert(static_cast<int>(code)).second)
                    issues.push_back(
                        {"sparam_states", "Invalid or duplicate measured state code " +
                                              row["code"].dump() + " for " +
                                              row["file"].get_ref<const std::string &>()});
            }
        }
    }
    return issues;
}

const char *sourceName(DefinitionSource source) {
    switch (source) {
    case DefinitionSource::Extension:
        return "Extension data pack";
    case DefinitionSource::BuiltIn:
        return "Built-in";
    case DefinitionSource::Global:
        return "Global";
    case DefinitionSource::Team:
        return "Team";
    case DefinitionSource::Project:
        return "Project";
    }
    return "Unknown";
}

bool partNumberMatches(std::string_view lhs, std::string_view rhs) {
    return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    });
}

std::string libraryPartKey(const ComponentDefinition &definition) {
    return definition.type + ":" +
           partNumberFileSegment(normalizedPartNumber(definition.part_number));
}

namespace {
void sortPartDefinitions(LibraryPart &part) {
    std::sort(part.definitions.begin(), part.definitions.end(), [](const auto *a, const auto *b) {
        if (a->source != b->source)
            return a->source > b->source;
        return a->source_path < b->source_path;
    });
}
} // namespace

const ComponentDefinition *LibraryPart::effective() const {
    if (definitions.empty() ||
        (definitions.size() > 1 && definitions[0]->source == definitions[1]->source))
        return nullptr;
    return definitions.front();
}

std::string LibraryPart::diagnostic(std::string_view type, std::string_view part_number) const {
    if (effective())
        return {};
    std::string message = "Library part '";
    message += part_number;
    message += "' (";
    message += type;
    if (definitions.empty())
        return message + ") is not in the Component Library.";
    const auto top = definitions.front()->source;
    message += std::string(") is ambiguous in the ") + sourceName(top) + " library:";
    for (const auto *definition : definitions) {
        if (definition->source != top)
            break;
        message += "\n" + definition->source_path;
    }
    message += "\nRemove extra definitions or give them distinct part numbers, then refresh "
               "the Component Library.";
    return message;
}

ComponentLibrary::ComponentLibrary() : m_revision(nextLibraryRevision()) {}

void ComponentLibrary::touchRevision() { m_revision = nextLibraryRevision(); }

void ComponentLibrary::indexDefinition(ComponentDefinition def) {
    touchRevision();
    for (auto &existing : m_definitions) {
        if (existing.source != def.source || existing.source_path != def.source_path)
            continue;
        if (def.source_path.empty() && (existing.type != def.type ||
                                        !partNumberMatches(existing.part_number, def.part_number)))
            continue;
        existing = std::move(def);
        return;
    }
    m_definitions.push_back(std::move(def));
}

void ComponentLibrary::upsert(const ComponentDefinition &def) {
    // Issue #79: an invalid definition must never enter the in-memory library,
    // where it would surface in the browser (insertion UI). loadFile() drops
    // issue-ful files and the authoring form refuses to save them, so this
    // guards direct callers. Validation is recomputed from type/parameters:
    // the caller-maintained `issues` cache is untrusted — a hand-built
    // definition can carry an empty list for a definition that is not valid.
    const auto issues = validate(def.type, def.parameters);
    if (!issues.empty()) {
        LOG_WARN("ComponentLibrary: refusing to upsert %s (%s): %zu validation issue(s)",
                 def.part_number.c_str(), def.type.c_str(), issues.size());
        return;
    }
    // A definition saved from the Component Form carries bare data_files entries; read the
    // declared S-parameter files relative to the definition's own folder so the browser,
    // Inspector, and RF Budget see the same coverage as after a scan/loadFile.
    ComponentDefinition indexed = def;
    if (!indexed.source_path.empty()) {
        fs::path json_dir = fs::path(indexed.source_path).parent_path();
        if (json_dir.empty())
            json_dir = ".";
        std::error_code dir_ec;
        if (fs::is_directory(json_dir, dir_ec)) {
            for (DataFileRef &ref : indexed.data_files) {
                if (ref.type != "s_parameters")
                    continue;
                ref.info = TouchstoneFileInfo{};
                inspectSparamFile(ref, json_dir, indexed.source_path);
            }
        }
    }
    indexDefinition(std::move(indexed));
}

ComponentLibraryDeleteResult
ComponentLibrary::removeEntry(const ComponentDefinition &def,
                              const std::vector<fs::path> &writable_roots) {
    const auto refuse = [](std::string reason) {
        ComponentLibraryDeleteResult result;
        result.status = ComponentLibraryDeleteStatus::NotDeletable;
        result.message = std::move(reason);
        LOG_WARN("ComponentLibrary: delete refused: %s", result.message.c_str());
        return result;
    };

    if (def.source != DefinitionSource::Project && def.source != DefinitionSource::Global)
        return refuse("this part's source root is read-only (Team and Built-in parts cannot "
                      "be deleted)");
    if (def.source_path.empty())
        return refuse("the part has no source file on disk");

    // The JSON must sit inside one of the writable roots. A `..`-carrying
    // path cannot match a canonical root prefix, so traversal is refused here too.
    const fs::path json_path(def.source_path);
    const fs::path *containing_root = nullptr;
    for (const auto &root : writable_roots) {
        if (pathWithinRoot(root, json_path)) {
            containing_root = &root;
            break;
        }
    }
    if (!containing_root)
        return refuse("the part's file lies outside the user-writable library roots");

    // Collect every deletion target before touching the disk, so a refusal
    // never leaves a partial deletion behind. Data files resolve and are
    // contained exactly as instantiate() resolves them, against the JSON's
    // own directory.
    const fs::path json_dir = json_path.parent_path();
    std::vector<fs::path> targets;
    targets.reserve(def.data_files.size() + 1);
    for (const DataFileRef &ref : def.data_files) {
        const auto resolved = resolveDataFilePath(json_dir, ref.path);
        if (!resolved)
            return refuse("data file '" + ref.path +
                          "' does not resolve inside the part's "
                          "directory");
        targets.push_back(*resolved);
    }
    targets.push_back(json_path);

    ComponentLibraryDeleteResult result;
    std::error_code ec;
    for (const auto &target : targets) {
        fs::remove(target, ec);
        if (ec) {
            auto reason = "Could not remove " + target.string() + ": " + ec.message();
            LOG_WARN("ComponentLibrary: %s", reason.c_str());
            if (!result.message.empty())
                result.message += '\n';
            result.message += reason;
        }
    }

    // The JSON is the final target and the entry's identity. Keep the row when
    // that removal fails; a missing file already satisfies the removal.
    if (!ec) {
        const auto source = def.source;
        const auto stored_path = def.source_path;
        std::erase_if(m_definitions, [&](const auto &entry) {
            return entry.source == source && entry.source_path == stored_path;
        });
        touchRevision();
        result.status = ComponentLibraryDeleteStatus::Deleted;
    }
    return result;
}

ComponentLibraryCreateResult ComponentLibrary::createUserEntry(ComponentDefinition definition,
                                                               const fs::path &library_root) {
    ComponentLibraryCreateResult result;
    const auto invalidDefinition = [](std::vector<ValidationIssue> issues) {
        ComponentLibraryCreateResult invalid;
        invalid.status = ComponentLibraryCreateStatus::InvalidDefinition;
        invalid.issues = std::move(issues);
        return invalid;
    };
    const auto ioFailure = [](std::string message) {
        ComponentLibraryCreateResult failure;
        failure.status = ComponentLibraryCreateStatus::IoError;
        failure.message = std::move(message);
        LOG_WARN("ComponentLibrary: %s", failure.message.c_str());
        return failure;
    };

    std::vector<ValidationIssue> issues;
    const auto *descriptor = ComponentTypeRegistry::instance().find(definition.type);
    if (!descriptor || !descriptor->authorable) {
        issues.push_back({"type", "Component type is unknown or not authorable"});
        return invalidDefinition(std::move(issues));
    }
    if (definition.part_number.find_first_not_of(" \t\r\n") == std::string::npos)
        issues.push_back({"part_number", "Part number is required"});
    if (!definition.parameters.is_object())
        issues.push_back({"parameters", "Parameters must be an object"});
    if (!definition.data_files.empty())
        issues.push_back({"data_files", "Agent-created entries cannot include data files"});

    if (definition.parameters.is_object()) {
        for (const auto &[key, value] : definition.parameters.items()) {
            static_cast<void>(value);
            bool path_parameter = false;
            for (const char *path_key : kPathParameterKeys)
                path_parameter = path_parameter || key == path_key;
            if (path_parameter) {
                issues.push_back({key, "File-path parameters are not supported"});
                continue;
            }

            const auto field = std::find_if(
                descriptor->fields.begin(), descriptor->fields.end(),
                [&key](const ParameterField &candidate) { return candidate.key == key; });
            if (field == descriptor->fields.end()) {
                issues.push_back({key, "Unknown component-library parameter"});
            } else if (field->kind == FieldKind::FilePath) {
                issues.push_back({key, "File-path parameters are not supported"});
            }
        }
    }

    auto parameter_issues = validate(definition.type, definition.parameters);
    issues.insert(issues.end(), std::make_move_iterator(parameter_issues.begin()),
                  std::make_move_iterator(parameter_issues.end()));
    if (!issues.empty())
        return invalidDefinition(std::move(issues));

    const std::string wanted_part = normalizedPartNumber(definition.part_number);
    for (const auto &existing : m_definitions) {
        if (existing.type == definition.type &&
            partNumberMatches(existing.part_number, definition.part_number)) {
            result.status = ComponentLibraryCreateStatus::AlreadyExists;
            result.message = "A component with this type and part number already exists";
            return result;
        }
    }

    nlohmann::json serialized{{"schema_version", 2},
                              {"type", definition.type},
                              {"part_number", definition.part_number},
                              {"manufacturer", definition.manufacturer},
                              {"description", definition.description},
                              {"parameters", definition.parameters},
                              {"notes", definition.notes}};
    const std::string contents = serialized.dump(2);

    m_definitions.reserve(m_definitions.size() + 1);

    // Inspect the supplied path before absolute() may normalize `..` on Windows.
    for (const auto &component : library_root) {
        if (component == "..")
            return ioFailure("component library root contains parent traversal");
    }

    std::error_code ec;
    const fs::path absolute_root = fs::absolute(library_root, ec);
    if (ec)
        return ioFailure("could not resolve component library root: " + ec.message());
    for (const auto &component : absolute_root) {
        if (component == "..")
            return ioFailure("component library root contains parent traversal");
    }
    const fs::path root = absolute_root.lexically_normal();
    std::string directory_error;
    if (!ensureLibraryDirectory(root.parent_path(), directory_error) ||
        !ensureLibraryDirectory(root, directory_error))
        return ioFailure(std::move(directory_error));

    const fs::path type_directory = root / definition.type;
    if (!ensureLibraryDirectory(type_directory, directory_error))
        return ioFailure(std::move(directory_error));

    const fs::path agent_directory = type_directory / ".mcp";
    if (!ensureLibraryDirectory(agent_directory, directory_error))
        return ioFailure(std::move(directory_error));

    // A normalized, escaped part-number filename makes the no-replace hard link below reject
    // concurrent duplicate MCP creations even when their manufacturers differ.
    const fs::path destination = agent_directory / (partNumberFileSegment(wanted_part) + ".json");

    const fs::file_status destination_status = fs::symlink_status(destination, ec);
    if (ec == std::errc::no_such_file_or_directory) {
        ec.clear();
    } else if (ec) {
        return ioFailure("could not inspect component destination: " + ec.message());
    } else if (destination_status.type() != fs::file_type::not_found) {
        result.status = ComponentLibraryCreateStatus::AlreadyExists;
        result.message = "A component file already exists at the destination";
        return result;
    }

    static std::atomic<unsigned long long> staging_sequence{0};
    const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path staging_directory;
    bool staging_directory_created = false;
    for (int attempt = 0; attempt < 16; ++attempt) {
        staging_directory = type_directory / (".component-create-" + std::to_string(timestamp) +
                                              "-" + std::to_string(staging_sequence.fetch_add(1)));
        ec.clear();
        staging_directory_created = fs::create_directory(staging_directory, ec);
        if (staging_directory_created)
            break;
        if (ec && ec != std::errc::file_exists)
            return ioFailure("could not reserve component staging directory: " + ec.message());
    }
    if (!staging_directory_created)
        return ioFailure("could not reserve a unique component staging directory");

    const fs::path staging_file = staging_directory / "definition.tmp";
    const auto cleanupStaging = [&] {
        std::error_code cleanup_error;
        fs::remove(staging_file, cleanup_error);
        cleanup_error.clear();
        fs::remove(staging_directory, cleanup_error);
        if (cleanup_error)
            LOG_WARN("ComponentLibrary: could not remove staging directory %s: %s",
                     staging_directory.string().c_str(), cleanup_error.message().c_str());
    };

    std::ofstream output(staging_file, std::ios::binary);
    if (!output) {
        cleanupStaging();
        return ioFailure("could not open temporary component definition");
    }
    output << contents;
    output.flush();
    if (!output) {
        output.close();
        cleanupStaging();
        return ioFailure("could not write temporary component definition");
    }
    output.close();
    if (!output) {
        cleanupStaging();
        return ioFailure("could not close temporary component definition");
    }

    ec.clear();
    fs::create_hard_link(staging_file, destination, ec);
    if (ec) {
        std::error_code status_error;
        const fs::file_status current_status = fs::symlink_status(destination, status_error);
        cleanupStaging();
        if (!status_error && current_status.type() != fs::file_type::not_found) {
            result.status = ComponentLibraryCreateStatus::AlreadyExists;
            result.message = "A component file already exists at the destination";
            return result;
        }
        return ioFailure("could not publish component definition: " + ec.message());
    }

    definition.schema_version = 2;
    definition.source_path = destination.string();
    definition.issues.clear();
    try {
        indexDefinition(std::move(definition));
    } catch (...) {
        std::error_code remove_error;
        fs::remove(destination, remove_error);
        cleanupStaging();
        throw;
    }
    cleanupStaging();

    result.status = ComponentLibraryCreateStatus::Created;
    result.path = destination;
    return result;
}

void ComponentLibrary::loadFile(const std::string &filepath, DefinitionSource source) {
    const auto reject = [&](std::string reason) {
        LOG_WARN("ComponentLibrary: rejecting %s: %s", filepath.c_str(), reason.c_str());
        m_rejected_definitions.push_back({source, filepath, std::move(reason)});
    };
    std::ifstream ifs(filepath);
    if (!ifs.is_open()) {
        reject("Cannot open definition file.");
        return;
    }

    nlohmann::json j;
    try {
        ifs >> j;

        // Explicit required-field validation: a syntactically valid but
        // wrong-typed required field is a malformed entry, not a definition.
        if (!j.is_object() || !j.contains("type") || !j["type"].is_string() ||
            !j.contains("part_number") || !j["part_number"].is_string() ||
            !j.contains("parameters") || !j["parameters"].is_object()) {
            reject("Expected a string type, a string part_number, and a parameters object.");
            return;
        }

        ComponentDefinition def;
        if (j.contains("schema_version") && j["schema_version"].is_number_integer()) {
            // A JSON integer can exceed int range; verify representability
            // before get<int>(), which would throw and discard an
            // otherwise-valid definition. Mirrors extension_manifest.cpp.
            const auto in_range = [&]() {
                if (j["schema_version"].is_number_unsigned()) {
                    return j["schema_version"].get<unsigned long long>() <=
                           static_cast<unsigned long long>(std::numeric_limits<int>::max());
                }
                const auto raw = j["schema_version"].get<long long>();
                return raw >= static_cast<long long>(std::numeric_limits<int>::min()) &&
                       raw <= static_cast<long long>(std::numeric_limits<int>::max());
            }();
            if (in_range) {
                def.schema_version = j["schema_version"].get<int>();
            } else {
                LOG_WARN("ComponentLibrary: schema_version is out of int range in %s",
                         filepath.c_str());
                def.schema_version = 1;
            }
        } else {
            if (j.contains("schema_version")) {
                LOG_WARN("ComponentLibrary: schema_version is not an integer in %s",
                         filepath.c_str());
            }
            def.schema_version = 1;
        }
        def.type = j["type"].get<std::string>();
        def.part_number = j["part_number"].get<std::string>();

        // Optional string fields: leave the default empty string when the
        // value is present but not a string.
        const auto optionalString = [&](const char *key) {
            return j.contains(key) && j[key].is_string() ? j[key].get<std::string>()
                                                         : std::string{};
        };
        def.manufacturer = optionalString("manufacturer");
        def.description = optionalString("description");
        def.notes = optionalString("notes");

        def.parameters = j["parameters"];
        def.test_conditions = j.value("test_conditions", nlohmann::json::object());
        def.source_path = filepath;
        def.issues = validate(def.type, def.parameters);

        // Parse data_files, isolating malformed entries: only array entries
        // that are objects with string type/path are kept.
        if (j.contains("data_files")) {
            if (!j["data_files"].is_array()) {
                LOG_WARN("ComponentLibrary: data_files is not an array in %s", filepath.c_str());
            } else {
                for (std::size_t i = 0; i < j["data_files"].size(); ++i) {
                    const auto &df = j["data_files"][i];
                    if (!df.is_object() || !df.contains("type") || !df["type"].is_string() ||
                        !df.contains("path") || !df["path"].is_string()) {
                        LOG_WARN("ComponentLibrary: skipping malformed data_files[%zu] in %s", i,
                                 filepath.c_str());
                        continue;
                    }
                    DataFileRef ref{df["type"].get<std::string>(), df["path"].get<std::string>()};
                    if (df.contains("metadata"))
                        ref.declared_metadata = parseDeclaredMetadata(df["metadata"], filepath, i);
                    inspectSparamFile(ref, fs::path(filepath).parent_path(), filepath);
                    def.data_files.push_back(std::move(ref));
                }
            }
        }

        // Issue #79: reject, don't retain, definitions whose parameters fail
        // type/range/enum validation (or whose type is unknown). They must
        // never reach the insertion UI or engine factory; the file is logged
        // and skipped so valid siblings still load.
        if (!def.issues.empty()) {
            std::string reason;
            for (const auto &issue : def.issues) {
                if (!reason.empty())
                    reason += "\n";
                reason += (issue.field.empty() ? "definition" : issue.field) + ": " + issue.message;
            }
            reject(std::move(reason));
            return;
        }

        def.source = source;
        indexDefinition(std::move(def));
    } catch (const nlohmann::json::exception &e) {
        // Covers parse_error AND type_error (e.g. a required field present but
        // wrong-typed). A malformed library entry is skipped, not fatal.
        reject(std::string("Invalid JSON: ") + e.what());
        return;
    } catch (const std::exception &e) {
        // A non-JSON exception (e.g. from the parser or filesystem layer)
        // stays inside the file boundary so sibling files are still visited.
        reject(e.what());
        return;
    }
}

std::vector<const ComponentDefinition *> ComponentLibrary::all() const {
    std::vector<const ComponentDefinition *> result;
    result.reserve(m_definitions.size());
    for (const auto &def : m_definitions) {
        result.push_back(&def);
    }
    return result;
}

LibraryScanStatus ComponentLibrary::scan(const std::string &directory, DefinitionSource source) {
    if (directory.empty())
        return LibraryScanStatus::Disabled;
    std::error_code ec;
    const auto status = fs::status(directory, ec);
    if (status.type() == fs::file_type::not_found)
        return LibraryScanStatus::Missing;
    if (ec || !fs::is_directory(status)) {
        LOG_WARN("ComponentLibrary: invalid scan root %s: %s", directory.c_str(),
                 ec ? ec.message().c_str() : "not a directory");
        return LibraryScanStatus::Invalid;
    }
    if (source == DefinitionSource::Team) {
        // The recursive scan skips inaccessible subdirectories; don't let it mask an
        // inaccessible Team root itself as an empty checkout.
        fs::directory_iterator root(directory, ec);
        if (ec) {
            LOG_WARN("ComponentLibrary: cannot open Team root %s: %s", directory.c_str(),
                     ec.message().c_str());
            return LibraryScanStatus::Invalid;
        }
    }
    const auto rejected_before = m_rejected_definitions.size();
    bool loaded = false;
    bool invalid = false;
    try {
        fs::recursive_directory_iterator it(directory,
                                            fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        for (; it != end && !ec; it.increment(ec)) {
            std::error_code entry_ec;
            if (it->is_regular_file(entry_ec) && it->path().extension() == ".json") {
                const auto rejected = m_rejected_definitions.size();
                loadFile(it->path().string(), source);
                loaded = loaded || rejected == m_rejected_definitions.size();
            }
            if (entry_ec) {
                invalid = true;
                LOG_WARN("ComponentLibrary: status error for %s: %s", it->path().string().c_str(),
                         entry_ec.message().c_str());
            }
        }
        if (ec) {
            invalid = true;
            LOG_WARN("ComponentLibrary: scan ended with error in %s: %s", directory.c_str(),
                     ec.message().c_str());
        }
    } catch (const fs::filesystem_error &e) {
        invalid = true;
        LOG_WARN("ComponentLibrary: skipping unreadable directory in scan: %s", e.what());
    }
    if (invalid || m_rejected_definitions.size() != rejected_before)
        return LibraryScanStatus::Invalid;
    return loaded ? LibraryScanStatus::Loaded : LibraryScanStatus::Empty;
}

std::vector<const ComponentDefinition *> ComponentLibrary::byType(const std::string &type) const {
    std::vector<const ComponentDefinition *> result;
    for (const auto &def : m_definitions) {
        if (def.type == type)
            result.push_back(&def);
    }
    return result;
}

std::vector<LibraryPart> ComponentLibrary::parts() const {
    std::map<std::string, LibraryPart> grouped;
    for (const auto &definition : m_definitions)
        grouped[libraryPartKey(definition)].definitions.push_back(&definition);
    std::vector<LibraryPart> parts;
    parts.reserve(grouped.size());
    for (auto &[key, part] : grouped) {
        sortPartDefinitions(part);
        parts.push_back(std::move(part));
    }
    return parts;
}

LibraryPart ComponentLibrary::findPart(std::string_view type, std::string_view part_number) const {
    LibraryPart part;
    for (const auto &definition : m_definitions) {
        if (definition.type == type && partNumberMatches(definition.part_number, part_number))
            part.definitions.push_back(&definition);
    }
    sortPartDefinitions(part);
    return part;
}

std::vector<const ComponentDefinition *>
ComponentLibrary::highestRankedMatches(const std::string &type,
                                       std::string_view part_number) const {
    auto part = findPart(type, part_number);
    auto &matches = part.definitions;
    if (!matches.empty()) {
        const auto top = matches.front()->source;
        std::erase_if(matches, [top](const auto *def) { return def->source != top; });
    }
    return std::move(matches);
}

std::string ComponentLibrary::validateMeasuredDsaFiles(const ComponentDefinition &def) const {
    if (def.type != "digital_step_attenuator" || !def.parameters.contains("sparam_states"))
        return {};
    if (const auto issues = validate(def.type, def.parameters); !issues.empty())
        return issues.front().message;
    NodeGraphEngine graph;
    DigitalStepAttenuatorEngine dsa(0, graph);
    const auto issues = applyDefinition(def, dsa);
    return issues.empty() ? std::string{} : issues.front();
}

std::vector<std::string>
ComponentLibrary::applyDefinition(const ComponentDefinition &def, IComponentEngine &engine,
                                  std::vector<std::string> *ignored_files) const {
    std::vector<std::string> not_applied;
    const auto *descriptor = ComponentTypeRegistry::instance().find(def.type);
    if (!descriptor)
        return not_applied;

    const std::filesystem::path json_dir = std::filesystem::path(def.source_path).parent_path();
    // Issue #79: path-bearing *parameters* are resolved against the library
    // JSON's directory and containment-checked like data_files entries;
    // escaping paths are dropped so engine deserialize() never loads an
    // arbitrary file (mirrors the project-file load boundary).
    nlohmann::json params = def.parameters;
    if (params.is_object() && !def.source_path.empty()) {
        for (const char *key : kPathParameterKeys) {
            if (!params.contains(key) || !params[key].is_string())
                continue;
            const std::string value = params[key].get<std::string>();
            if (auto resolved = resolveDataFilePath(json_dir, value)) {
                params[key] = resolved->string();
            } else {
                LOG_WARN("ComponentLibrary: rejecting path parameter '%s' for "
                         "%s (must stay within the library directory)",
                         value.c_str(), def.part_number.c_str());
                params.erase(key);
                not_applied.push_back("Data file '" + value + "' for " + def.part_number +
                                      " is outside the library folder.");
            }
        }
    }
    // `sparam_mode` is an engine-state key the library schema does not type-check, so a library
    // JSON can carry any type for it. Read it through find() and is_boolean(), and drop a
    // non-boolean value: the engine's deserialize() accepts only a boolean.
    bool declared_sparam_mode = false;
    if (params.is_object()) {
        const auto sparam_mode = params.find("sparam_mode");
        if (sparam_mode != params.end()) {
            if (sparam_mode->is_boolean())
                declared_sparam_mode = sparam_mode->get<bool>();
            else {
                LOG_WARN("ComponentLibrary: ignoring non-boolean sparam_mode for %s",
                         def.part_number.c_str());
                params.erase(sparam_mode);
            }
        }
    }
    engine.deserialize(params);
    if (def.type == "digital_step_attenuator" && params.contains("sparam_states")) {
        auto recipe = params["sparam_states"];
        if (!recipe.is_array())
            return {"Measured DSA states must be a list"};
        for (auto &row : recipe) {
            if (!row.is_object() || !row.contains("file") || !row["file"].is_string())
                return {"Measured DSA state must name a .s2p file"};
            const auto file = row["file"].get<std::string>();
            const auto path =
                def.source_path.empty() ? std::nullopt : resolveDataFilePath(json_dir, file);
            if (!path)
                return {"Measured DSA code " + row.value("code", nlohmann::json()).dump() +
                        ": file is missing or outside the library folder: " + file};
            row["file"] = path->string();
        }
        auto &dsa = static_cast<DigitalStepAttenuatorEngine &>(engine);
        if (auto error = dsa.importMeasuredStates(recipe); !error.empty())
            return {std::move(error)};
    }

    bool sparam_data_file_consumed = false;
    bool sparam_reported = false;
    for (const auto &df : def.data_files) {
        if (df.type != "s_parameters")
            continue;
        if (!descriptor->supports_sparam_file) {
            LOG_WARN("ComponentLibrary: ignoring S-param data file '%s' for unsupported "
                     "component type '%s' (%s)",
                     df.path.c_str(), def.type.c_str(), def.part_number.c_str());
            if (ignored_files &&
                (def.type != "digital_step_attenuator" || !params.contains("sparam_states")))
                ignored_files->push_back("S-parameter file '" + df.path +
                                         "' is not supported for this component type.");
            continue;
        }
        if (!descriptor->load_sparam_file) {
            LOG_WARN("ComponentLibrary: no S-param loader registered for '%s' (%s)",
                     def.type.c_str(), def.part_number.c_str());
            continue;
        }
        if (sparam_data_file_consumed) {
            LOG_WARN("ComponentLibrary: ignoring additional S-param data file '%s' for %s "
                     "(only one S-param file can be loaded)",
                     df.path.c_str(), def.part_number.c_str());
            continue;
        }
        if (def.source_path.empty()) {
            LOG_WARN("ComponentLibrary: no library folder to resolve S-param data file '%s' "
                     "for %s",
                     df.path.c_str(), def.part_number.c_str());
            not_applied.push_back(def.part_number + " has no library folder to resolve '" +
                                  df.path + "' against.");
            continue;
        }

        // Keep data-file reads confined to the library JSON's directory;
        // absolute paths and '..' escapes are rejected rather than used.
        const auto sparam_path = resolveDataFilePath(json_dir, df.path);
        if (!sparam_path) {
            LOG_WARN("ComponentLibrary: rejecting S-param data file path '%s' for %s "
                     "(must stay within the library directory)",
                     df.path.c_str(), def.part_number.c_str());
            not_applied.push_back("Data file '" + df.path + "' for " + def.part_number +
                                  " is outside the library folder.");
            // This file is the one the S-parameter mode reported; do not add a second sentence.
            sparam_reported = true;
            continue;
        }

        sparam_data_file_consumed = true;
        if (descriptor->load_sparam_file(engine, sparam_path->string())) {
            LOG_INFO("Loaded S-param file for %s: %s", def.part_number.c_str(),
                     sparam_path->string().c_str());
        } else {
            LOG_WARN("Failed to load S-param file for %s: %s (S-param mode remains disabled)",
                     def.part_number.c_str(), sparam_path->string().c_str());
            not_applied.push_back("S-parameter file '" + sparam_path->string() + "' for " +
                                  def.part_number + " did not load.");
            sparam_reported = true;
        }
    }

    // deserialize() turns S-parameter mode on only when the declared file loads with two or
    // more ports. A declared mode that stays off therefore means the declared path did not load.
    if (!sparam_reported && declared_sparam_mode &&
        !engine.serialize().value("sparam_mode", false)) {
        for (const char *key : {"sparam_filepath", "sparam_path"}) {
            if (params.contains(key) && params[key].is_string() &&
                !params[key].get<std::string>().empty()) {
                not_applied.push_back("S-parameter file '" + params[key].get<std::string>() +
                                      "' for " + def.part_number + " did not load.");
                break;
            }
        }
    }

    if (const auto *amp = dynamic_cast<const AmplifierEngine *>(&engine)) {
        if (!amp->ampFilepath().empty() && !amp->ampLoaded())
            not_applied.push_back("AMP file '" + amp->ampFilepath() + "' for " + def.part_number +
                                  " did not load: " + amp->ampError() + ".");
        if (!amp->ampfFilepath().empty() && !amp->ampfBlockSelected())
            not_applied.push_back("amp-f file '" + amp->ampfFilepath() + "' for " +
                                  def.part_number + ": " + amp->ampfError() + ".");
    }
    return not_applied;
}

IComponentEngine *ComponentLibrary::instantiate(const ComponentDefinition &def,
                                                CircuitRuntime &runtime,
                                                GraphEditorActions &editor_actions,
                                                std::optional<int> component_id,
                                                std::vector<std::string> *diagnostics) {
    const auto refuse = [&](std::string reason) -> IComponentEngine * {
        LOG_WARN("ComponentLibrary: failed to instantiate '%s' (%s): %s", def.part_number.c_str(),
                 def.type.c_str(), reason.c_str());
        if (diagnostics) {
            diagnostics->clear();
            diagnostics->push_back(std::move(reason));
        }
        return nullptr;
    };
    const auto *descriptor = ComponentTypeRegistry::instance().find(def.type);
    if (!descriptor)
        return refuse("Unknown component type: " + def.type);
    // Issue #79: the library never stores issue-ful definitions (loadFile and
    // upsert reject them), so an invalid definition reaching the factory is a
    // direct-caller bug; refuse instead of creating a broken engine. Validation
    // is recomputed from type/parameters — never trust the caller-maintained
    // `issues` cache, which a hand-built definition can leave empty.
    const auto issues = validate(def.type, def.parameters);
    if (!issues.empty())
        return refuse(issues.front().message);

    IComponentEngine *result =
        component_id ? runtime.createComponentWithId(descriptor->create, *component_id)
                     : runtime.createComponent(descriptor->create);
    if (!result)
        return refuse("The component factory could not create an engine.");

    // The runtime factory registers the engine in its owned registry and graph;
    // any failure below rolls it back through runtime removal so no partial
    // component survives and no post-creation exception escapes to the caller.
    try {
        if (diagnostics)
            diagnostics->clear();
        auto failed = applyDefinition(def, *result, diagnostics);
        if (def.type == "digital_step_attenuator" && def.parameters.contains("sparam_states") &&
            !failed.empty())
            throw std::runtime_error(failed.front());

        if (!def.part_number.empty() &&
            !editor_actions.setNodePartNumber(result->graphNodeId(), def.part_number))
            throw std::logic_error("failed to set component part number");
        if (diagnostics) {
            for (auto &message : failed)
                diagnostics->push_back(std::move(message));
        }
    } catch (const std::exception &e) {
        // A definition that passes field validation can still trip an engine
        // deserialize() on an engine-state key the library schema does not
        // describe (e.g. "enable_nonlinear" as a string).
        try {
            runtime.removeComponent(result->graphNodeId());
        } catch (...) {
            // Removal failure must not mask the rollback outcome.
        }
        return refuse(e.what());
    }
    return result;
}
