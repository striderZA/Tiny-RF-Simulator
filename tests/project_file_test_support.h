#pragma once

// Support for tests that read a SAVED .rfsim file as the project document.
// A v3 container stores the manifest at the path and the document root in
// "<path>.parts/document.json"; a legacy v1/v2 single file is its own
// document root. These helpers unwrap that difference so a test asserting
// document content stays about the document, not the storage layout.

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

namespace project_file_test_support {

// The sidecar directory / document part a container at |container| uses.
inline std::filesystem::path partsDirectory(const std::filesystem::path &container) {
    std::filesystem::path parts = container;
    parts += ".parts";
    return parts;
}
inline std::filesystem::path documentPartPath(const std::filesystem::path &container) {
    return partsDirectory(container) / "document.json";
}

inline std::string readFileText(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

inline nlohmann::json readJsonFile(const std::filesystem::path &path) {
    std::ifstream in(path);
    nlohmann::json j;
    in >> j;
    return j;
}

// True when the file at |path| is a v3 container manifest (rather than a
// legacy single file or a fixture).
inline bool isContainerManifest(const std::filesystem::path &path) {
    std::ifstream in(path);
    if (!in)
        return false;
    nlohmann::json root;
    try {
        in >> root;
    } catch (const std::exception &) {
        return false;
    }
    return root.is_object() && root.contains("format") && root["format"].is_string() &&
           root["format"] == "rf-simulator-project";
}

// The document root a save produced: the document part of a v3 container,
// or the legacy single-file root as-is. The file must exist and parse.
inline nlohmann::json readSavedDocument(const std::filesystem::path &path) {
    if (isContainerManifest(path))
        return readJsonFile(documentPartPath(path));
    return readJsonFile(path);
}

} // namespace project_file_test_support
