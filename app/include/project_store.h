#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

// Storage seam for the project document (TRS-99 Part VI follow-up 3).
// ProjectDocument (project_serializer.h) owns what a project is — the
// toJson/fromJson transformation between the live state and the JSON root;
// a store owns where that root lives. read() yields the same root fromJson()
// accepts and write() consumes the root toJson() produces, so a different
// store cannot change the document format.
//
// SingleFileProjectStore is the only implementation today and holds exactly
// the file behaviour ProjectSerializer::save()/load() had before the split:
// one .rfsim file, written atomically and read under a size cap. The
// container format (TRS-99 follow-up 4) adds its store behind this
// interface.
class ProjectStore {
  public:
    virtual ~ProjectStore() = default;

    // Persists |root| at |path|. False on serialization or write failure
    // (logged); on any failure the previous file at |path| is left intact.
    virtual bool write(const std::string &path, nlohmann::json root) = 0;

    // The document root stored at |path|, or nullopt on open, size-cap, or
    // parse failure (logged). The result feeds fromJson() unchanged.
    virtual std::optional<nlohmann::json> read(const std::string &path) = 0;
};

// The single-file .rfsim store: dump(2) pretty JSON published through the
// exclusive-create sibling "<path>.tmp" + rename discipline (issue #113),
// and a read that rejects files above 64 MiB before parsing, retrying the
// parse with receiver-requirements overflow-number recovery. Its
// implementation lives in project_serializer.cpp, beside the temp-file
// helpers it uses.
class SingleFileProjectStore : public ProjectStore {
  public:
    bool write(const std::string &path, nlohmann::json root) override;
    std::optional<nlohmann::json> read(const std::string &path) override;
};
