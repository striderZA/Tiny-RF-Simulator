#include "filter_library_export.h"

#include "component_library.h"

#include <nlohmann/json.hpp>

#include <cctype>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace filter_library_export {
namespace {

namespace fs = std::filesystem;

std::string normalizedPartNumber(const std::string &part_number) {
    std::string normalized = part_number;
    for (char &character : normalized) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return normalized;
}

enum class LibraryPathState { Absent, Present, Error };

// Distinguishes an absent destination from an existing file or link. symlink_status never
// follows the final component, so a symlink pointing outside the library is refused instead of
// being written through.
LibraryPathState libraryPathState(const fs::path &path, std::string &error) {
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory ||
        (!ec && status.type() == fs::file_type::not_found))
        return LibraryPathState::Absent;
    if (ec) {
        error = "Could not inspect " + path.string() + ": " + ec.message();
        return LibraryPathState::Error;
    }
    return LibraryPathState::Present;
}

// The library identity is (type, part number), not the part's folder. A part number already
// present under any manufacturer would win or be shadowed by precedence, so refuse it before
// writing a second copy.
bool partNumberInLibrary(const fs::path &root, const std::string &part_number) {
    std::error_code ec;
    if (!fs::exists(root, ec))
        return false;
    ComponentLibrary library;
    library.scan(root.string(), DefinitionSource::Project);
    const std::string wanted = normalizedPartNumber(part_number);
    for (const auto *definition : library.byType("filter")) {
        if (normalizedPartNumber(definition->part_number) == wanted)
            return true;
    }
    return false;
}

} // namespace

FilterLibraryExportResult exportFilterToLibrary(const FilterLibraryExportRequest &request) {
    FilterLibraryExportResult result;

    if (!request.design.valid) {
        result.status = FilterLibraryExportStatus::InvalidDesign;
        result.error =
            request.design.error.empty() ? "The filter design is not valid." : request.design.error;
        return result;
    }
    if (request.part_number.find_first_not_of(" \t\r\n") == std::string::npos) {
        result.status = FilterLibraryExportStatus::InvalidMetadata;
        result.error = "Enter a part number before exporting.";
        return result;
    }
    if (request.library_root.empty()) {
        result.status = FilterLibraryExportStatus::NoLibraryRoot;
        result.error = "No project library root is available.";
        return result;
    }

    std::error_code ec;
    const fs::path library_root = fs::absolute(request.library_root, ec).lexically_normal();
    if (ec) {
        result.error = "Could not resolve the project library root: " + ec.message();
        return result;
    }
    std::string directory_error;
    if (!ensureLibraryDirectory(library_root.parent_path(), directory_error) ||
        !ensureLibraryDirectory(library_root, directory_error) ||
        !ensureLibraryDirectory(library_root / "filters", directory_error)) {
        result.error = std::move(directory_error);
        return result;
    }

    if (partNumberInLibrary(library_root, request.part_number)) {
        result.status = FilterLibraryExportStatus::AlreadyExists;
        result.error = "A filter part named '" + request.part_number +
                       "' already exists in the project library.";
        return result;
    }

    const std::string part_segment = sanitizePathSegment(request.part_number, "filter");
    const std::string manufacturer_segment = sanitizePathSegment(request.manufacturer, "unknown");
    const fs::path directory = library_root / "filters" / manufacturer_segment;
    const fs::path definition_path = directory / (part_segment + ".json");
    // Reuse the component-authoring containment rule for the copied data file name.
    const auto data_destination =
        dataFileCopyDestination(directory.string(), part_segment + ".s2p");
    if (!data_destination) {
        result.status = FilterLibraryExportStatus::UnsafeName;
        result.error = "Refusing unsafe S-parameter file name for part '" + part_segment + "'.";
        return result;
    }
    const fs::path data_path = *data_destination;

    std::string path_error;
    const LibraryPathState definition_state = libraryPathState(definition_path, path_error);
    if (definition_state == LibraryPathState::Error) {
        result.error = std::move(path_error);
        return result;
    }
    const LibraryPathState data_state = libraryPathState(data_path, path_error);
    if (data_state == LibraryPathState::Error) {
        result.error = std::move(path_error);
        return result;
    }
    if (definition_state == LibraryPathState::Present || data_state == LibraryPathState::Present) {
        result.status = FilterLibraryExportStatus::AlreadyExists;
        result.error =
            "A filter part named '" + part_segment + "' already exists in the project library.";
        return result;
    }

    if (!ensureLibraryDirectory(directory, directory_error)) {
        result.error = std::move(directory_error);
        return result;
    }

    const std::string s2p = filter_synthesis::touchstoneS2P(request.design);
    if (s2p.empty()) {
        result.status = FilterLibraryExportStatus::InvalidDesign;
        result.error = "The S2P export could not be generated.";
        return result;
    }

    {
        std::ofstream out(data_path, std::ios::binary);
        out << s2p;
        if (!out.good()) {
            out.close();
            fs::remove(data_path, ec);
            result.error = "Could not write " + data_path.string();
            return result;
        }
    }

    const char *filter_type = "LPF";
    double fc_low = request.design.cutoff_Hz;
    double fc_high = request.design.cutoff_Hz;
    if (request.design.response == filter_synthesis::FilterResponse::Highpass) {
        filter_type = "HPF";
    } else if (request.design.response == filter_synthesis::FilterResponse::Bandpass) {
        filter_type = "BPF";
        fc_low = request.design.low_cutoff_Hz;
        fc_high = request.design.high_cutoff_Hz;
    }

    nlohmann::json definition;
    definition["schema_version"] = 1;
    definition["type"] = "filter";
    definition["part_number"] = request.part_number;
    definition["manufacturer"] = request.manufacturer;
    definition["description"] = request.description;
    definition["parameters"] = {
        {"filter_type", filter_type}, {"fc_low_Hz", fc_low}, {"fc_high_Hz", fc_high}};
    definition["data_files"] = nlohmann::json::array(
        {{{"type", "s_parameters"}, {"path", data_path.filename().string()}}});
    std::string notes = std::string("Synthesized ") +
                        filter_synthesis::familyName(request.design.family) + " " +
                        filter_synthesis::responseName(request.design.response) + ", order " +
                        std::to_string(request.design.order) + ", ";
    if (request.design.response == filter_synthesis::FilterResponse::Bandpass)
        notes += std::to_string(fc_low) + "-" + std::to_string(fc_high) + " Hz, ";
    else
        notes += "cutoff " + std::to_string(fc_low) + " Hz, ";
    notes += std::to_string(request.design.impedance_ohm) + " ohm.";
    definition["notes"] = notes;

    {
        std::ofstream out(definition_path, std::ios::binary);
        out << definition.dump(2) << "\n";
        if (!out.good()) {
            out.close();
            fs::remove(definition_path, ec);
            fs::remove(data_path, ec);
            result.error = "Could not write " + definition_path.string();
            return result;
        }
    }

    result.ok = true;
    result.status = FilterLibraryExportStatus::Ok;
    result.definition_path = definition_path;
    result.data_path = data_path;
    return result;
}

} // namespace filter_library_export
