#pragma once

#include <map>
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

// One test-flow selection as the container stores it (TRS-99 follow-up 7):
// the manifest's `flows[]` entry, a reference to a plain .json flow file
// that stays where the user saved it — never a part, never copied into the
// sidecar. path is always absolute: read() resolves a stored relative path
// against the container's directory. non_portable marks a file stored
// absolute because it lies outside the project folder; write() derives it
// from the path, and read() refuses a manifest where the flag and the path
// form disagree. write() also refuses a flow path inside any *.parts sidecar
// directory: Save As releases sidecars with remove_all and would destroy
// the referenced file behind the manifest's back.
struct FlowReference {
    std::string path;
    bool non_portable = false;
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

    // The document root stored at |path| re-read for a reload: the same
    // structure, containment, ownership, and torn-save validation as read(),
    // but a declared part whose bytes no longer match the manifest digest is
    // ADOPTED instead of refused — that mismatch is the external edit being
    // reloaded — and its actual digest becomes the staged recorded one. A
    // missing, torn, or corrupt part still fails. This path never reports
    // lastReadRequiresReset(): a reload never resets the live project, so
    // the facade keeps it on every failure (TRS-99 follow-up 8).
    virtual std::optional<nlohmann::json> readForReload(const std::string &path) = 0;

    // True when the last read() failed because a declared container part was
    // missing, mismatched, or corrupt: the facade then runs the resetting
    // fail-closed contract (the issue #113 section-shape semantics) instead
    // of leaving the live project in place. Unreadable files and refused
    // format/version gates keep the live project (the version-gate rule).
    virtual bool lastReadRequiresReset() const { return false; }

    // True when the last readForReload() adopted at least one part whose
    // bytes no longer matched the manifest digest. The caller must persist
    // that adoption (a save) before treating the project as clean: the
    // manifest still declares the pre-edit digests, and a container whose
    // manifest disagrees with its parts fails closed on its next open.
    // Cleared by every read that does not commit an adoption.
    virtual bool reloadAdoptedParts() const { return false; }

    // The load attempt's outcome. Restored commits the identity read()
    // staged (container: the manifest project_id; legacy: none, so the next
    // save mints one); Reset forgets the current identity; Rejected keeps
    // it. Called for every load() outcome, including a failed read.
    virtual void finishLoad(StoreLoadOutcome) {}

    // New project: forget the identity and the previous save path, so a later
    // Save As can never remove another project's parts directory.
    virtual void forgetIdentity() {}

    // The test-flow selection the next write() records: an absolute path, or
    // empty for none (the panel's own convention). write() derives the stored
    // form against the target's folder; the input carries no flag.
    virtual void setFlowReference(std::string flow_path) {
        m_flow_reference_path = std::move(flow_path);
    }
    // The selection the last read() restored: resolved to an absolute path
    // against the container's directory, or nullopt when the container
    // declared none, the file was legacy, or the read failed.
    virtual const std::optional<FlowReference> &flowReference() const { return m_flow_reference; }

  protected:
    // write() input (set through setFlowReference); read() output (staged
    // into m_flow_reference, nullopt unless a container declared it).
    std::string m_flow_reference_path;
    std::optional<FlowReference> m_flow_reference;
};

// The container store (format version 5; reads versions 3 through 5).
// Layout: the manifest at |path| carries format,
// integer version 5 — a build that does not know a file's version refuses
// it at the format gate before restoring anything, so the published v0.34.5
// (reads 3) refuses a version-4-or-5 file and can never drop the section
// entries, a pre-flows build (reads 4) refuses a version-5 file and can
// never drop `flows`, while this build reads version 3 (pre-follow-up-6:
// sections inside document.json) and version 4 (no flows) — project_id,
// the file stem, the document part's
// file + sha256,
// receiver_requirements/rf_budget part entries while those sections are
// non-empty (empty sections are omitted), and — when the collection has
// records — graphs: [{id, name, file, sha256}] in record order plus
// active_graph by id; flows: [{file, non_portable?}] holds the selected
// test-flow file's reference (at most one entry, relative and flagless
// inside the project folder, absolute with non_portable outside — no part,
// no digest, the flow file stays a plain .json where it was); "<path>.parts/" holds ownership.json
// (the project_id echo), document.json (the remaining app-level sections),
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
    std::optional<nlohmann::json> readForReload(const std::string &path) override;
    bool lastReadRequiresReset() const override { return m_last_read_requires_reset; }
    bool reloadAdoptedParts() const override { return m_adopted_edits; }
    void finishLoad(StoreLoadOutcome outcome) override;
    void forgetIdentity() override;

  private:
    // read() and readForReload() share this body; |adopt_externally_edited|
    // turns a part-digest mismatch from a fail-closed refusal into an
    // adoption of the file's bytes (TRS-99 follow-up 8). Staging and the
    // reset flag are cleared on entry either way.
    std::optional<nlohmann::json> readImpl(const std::string &path, bool adopt_externally_edited);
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
    // Part digests keyed by part id (document, receiver_requirements,
    // rf_budget, graph:<id>): what this store last read from the manifest or
    // wrote for each declared part. read() stages the manifest's digests and
    // finishLoad(Restored) commits them; write() keeps each entry accurate
    // the moment its part is confirmed on disk (written or byte-identical),
    // so the next save can tell a part edited outside the app from its own
    // writes (TRS-99 follow-up 8).
    std::map<std::string, std::string> m_recorded_shas;
    std::map<std::string, std::string> m_staged_recorded_shas;
    // Set when readImpl(adopt) took a digest mismatch for at least one part
    // and cleared on every read entry and every finishLoad() outcome but
    // Restored: only a committed adoption matters to the caller (see
    // reloadAdoptedParts() on the base).
    bool m_adopted_edits = false;
};
