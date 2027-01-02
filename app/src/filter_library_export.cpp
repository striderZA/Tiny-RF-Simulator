#include "filter_library_export.h"

#include "component_library.h"

#include <nlohmann/json.hpp>

#include <cctype>
#include <fstream>
#include <string>
#include <system_error>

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

    if (partNumberInLibrary(request.library_root, request.part_number)) {
        result.status = FilterLibraryExportStatus::AlreadyExists;
        result.error = "A filter part named '" + request.part_number +
                       "' already exists in the project library.";
        return result;
    }

    const std::string part_segment = sanitizePathSegment(request.part_number, "filter");
    const std::string manufacturer_segment = sanitizePathSegment(request.manufacturer, "unknown");
    const fs::path directory = request.library_root / "filters" / manufacturer_segment;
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

    std::error_code ec;
    if (fs::exists(definition_path, ec) || fs::exists(data_path, ec)) {
        result.status = FilterLibraryExportStatus::AlreadyExists;
        result.error =
            "A filter part named '" + part_segment + "' already exists in the project library.";
        return result;
    }

    fs::create_directories(directory, ec);
    if (ec) {
        result.error = "Could not create the library directory: " + ec.message();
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
