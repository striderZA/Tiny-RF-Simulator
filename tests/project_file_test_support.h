#pragma once

// Support for tests that read a SAVED .rfsim file as the project document.
// A container stores the manifest at the path and splits the document
// behind it (app-level sections in "<path>.parts/document.json", the
// non-empty receiver-requirements and RF-budget sections in their own
// envelope parts, one part per graph record under "<path>.parts/graphs/");
// a legacy v1/v2 single file is its own document root. readSavedDocument()
// reassembles either through ContainerProjectStore::read() — the same root
// the app's load path feeds to fromJson() — so a test asserting document
// content stays about the document, not the storage layout.

#include "project_store.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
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

// True when the file at |path| is a container manifest (rather than a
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

// The document root a save produced: for a container the root the store
// reassembles (document part + per-graph and section parts, in the exact toJson() shape),
// for a legacy single file the root as-is. The file must exist, parse, and
// (for a container) pass the store's validation; a container that does not
// read throws, like a legacy file that does not parse.
inline nlohmann::json readSavedDocument(const std::filesystem::path &path) {
    if (isContainerManifest(path)) {
        ContainerProjectStore store;
        if (auto root = store.read(path.string()))
            return *root;
        throw std::runtime_error("readSavedDocument: container did not read: " + path.string());
    }
    return readJsonFile(path);
}

} // namespace project_file_test_support
