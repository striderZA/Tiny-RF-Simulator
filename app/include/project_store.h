#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

// Storage seam for the project document (TRS-99 Part VI follow-up 3, container
// format follow-up 4). ProjectDocument (project_serializer.h) owns what a
// project is — the toJson/fromJson transformation between the live state and
// the JSON root; a store owns where that root lives. read() yields the same
// root fromJson() accepts and write() consumes the root toJson() produces, so
// a different store cannot change the document format.
//
// ContainerProjectStore is the only implementation: a container writes the
// manifest at the given path and the document behind it in "<path>.parts/",
// and it also reads a legacy v1/v2 single file (no `format` key) — that read
// branch is what makes upgrade-on-save work. The store additionally tracks
// the project's container identity (project_id) across load/save, which the
// facade drives through finishLoad()/forgetIdentity() so Save As can refuse
// a foreign parts directory and remove only its own previous one.

// How a load attempt ended, for the store's identity bookkeeping.
enum class StoreLoadOutcome {
    Restored, // fromJson restored the project: commit the staged identity
    Reset,    // the live project was destroyed: forget any identity
    Rejected, // the live project stands: discard the staged identity
};

class ProjectStore {
  public:
    virtual ~ProjectStore() = default;

    // Persists |root| at |path|. False on serialization or write failure
    // (logged); on any failure the previous manifest at |path| is left
    // byte-identical. A failure after a part was rewritten leaves that part
    // newer than the manifest — the sha256 gate fails the state closed on
    // the next load (the torn-save contract).
    virtual bool write(const std::string &path, nlohmann::json root) = 0;

    // The document root stored at |path|, or nullopt on failure (logged).
    // The result feeds fromJson() unchanged.
    virtual std::optional<nlohmann::json> read(const std::string &path) = 0;

    // True when the last read() failed because a declared container part was
    // missing, mismatched, or corrupt: the facade then runs the resetting
    // fail-closed contract (the issue #113 section-shape semantics) instead
    // of leaving the live project in place. Unreadable files and refused
    // format/version gates keep the live project (the version-gate rule).
    virtual bool lastReadRequiresReset() const { return false; }

    // The load attempt's outcome. Restored commits the identity read()
    // staged (container: the manifest project_id; legacy: none, so the next
    // save mints one); Reset forgets the current identity; Rejected keeps
    // it. Called for every load() outcome, including a failed read.
    virtual void finishLoad(StoreLoadOutcome) {}

    // New project: forget the identity and the previous save path, so a later
    // Save As can never remove another project's parts directory.
    virtual void forgetIdentity() {}
};

// The container store (format version 4; reads versions 3 and 4). Layout:
// the manifest at |path| carries format,
// integer version 4 — a build that does not know a file's version refuses
// it at the format gate before restoring anything, so the published v0.34.5
// (reads 3) refuses a version-4 file and can never drop the section
// entries, while this build reads version 3 (pre-follow-up-6: sections
// inside document.json) — project_id, the file stem, the document part's
// file + sha256,
// receiver_requirements/rf_budget part entries while those sections are
// non-empty (empty sections are omitted), and — when the collection has
// records — graphs: [{id, name, file, sha256}] in record order plus
// active_graph by id; "<path>.parts/" holds ownership.json (the project_id
// echo), document.json (the remaining app-level sections),
// receiver_requirements.json and rf_budget.json (envelope parts: header
// format/version/id with the section verbatim under "payload" — never
// flattened, both sections carry their own "format" key), graphs/ (one part
// per record, named by its stable id), and journal.json only while a save is
// in flight. write() splits the root into those parts and skips any whose
// bytes on disk already match; read() validates the graph index, merges the
// declared section envelopes back in, and reassembles the exact toJson()
// shape (a manifest without graphs is a pre-split container and loads its
// document as-is; a manifest without a section entry keeps that section in
// document.json — the pre-follow-up-6 layout — and the next save splits it
// out). The manifest rename is the commit point; every read failure is
// logged with the offending part or entry named.
class ContainerProjectStore : public ProjectStore {
  public:
    bool write(const std::string &path, nlohmann::json root) override;
    std::optional<nlohmann::json> read(const std::string &path) override;
    bool lastReadRequiresReset() const override { return m_last_read_requires_reset; }
    void finishLoad(StoreLoadOutcome outcome) override;
    void forgetIdentity() override;

  private:
    // The live identity: set by a restored container load, minted by the
    // first save of a legacy or never-saved project, cleared on New and on
    // any load that resets the project.
    std::optional<std::string> m_project_id;
    // The last RESTORED path: a Save As to a different path releases this
    // location's parts, subject to the ownership checks in write(). A save
    // never becomes the previous path — only a load does — so a chain of
    // saves keeps every earlier target loadable (recent-files contract), and
    // a released source is forgotten (the project has moved).
    std::optional<std::string> m_previous_path;
    bool m_loaded_legacy = false; // the committed restore was a v1/v2 single file
    bool m_last_read_requires_reset = false;
    // Staged by read(), committed or discarded by finishLoad().
    std::optional<std::string> m_staged_project_id;
    std::optional<std::string> m_staged_path;
    bool m_staged_legacy = false;
};
