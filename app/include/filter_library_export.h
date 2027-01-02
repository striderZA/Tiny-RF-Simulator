#pragma once

#include "filter_synthesis.h"

#include <filesystem>
#include <string>

// Writes a synthesized filter as a project-library part: a Touchstone S2P data file beside a
// filter JSON definition that references it. The caller owns the project library
// root (the app resolves it beside the open project file) and refreshes the ComponentLibrary
// after a successful export. UI-free, so it is tested without an app.
namespace filter_library_export {

struct FilterLibraryExportRequest {
    filter_synthesis::Design design;
    std::string part_number;
    std::string manufacturer;
    std::string description;
    std::filesystem::path library_root; // rf-sim-libraries
};

enum class FilterLibraryExportStatus {
    Ok,
    InvalidDesign,
    InvalidMetadata,
    AlreadyExists,
    UnsafeName,
    NoLibraryRoot,
    IoError,
};

struct FilterLibraryExportResult {
    bool ok = false;
    FilterLibraryExportStatus status = FilterLibraryExportStatus::IoError;
    std::string error;
    std::filesystem::path definition_path;
    std::filesystem::path data_path;
};

FilterLibraryExportResult exportFilterToLibrary(const FilterLibraryExportRequest &request);

} // namespace filter_library_export
