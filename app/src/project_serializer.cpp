#include "project_serializer.h"
#include "circuit_runtime.h"
#include "component_guid.h"
#include "component_params.h"
#include "component_registry.h"
#include "component_type_registry.h"
#include "digital_step_attenuator_engine.h"
#include "graph_editor_actions.h"
#include "ideal_filter_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "logging_core.h"
#include "network_analyzer_engine.h"
#include "node_graph_engine.h"
#include "node_graph_widget.h"
#include "pfb_view_manager.h"
#include "project_format.h"
#include "sha256.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

// Outcome of removing a leftover "<target>.tmp" from an earlier save.
enum class StaleTempOutcome { Removed, Absent, Refused, Failed };

struct CreatedTempIdentity {
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~CreatedTempIdentity() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
#else
    int fd = -1;
    ~CreatedTempIdentity() {
        if (fd != -1)
            ::close(fd);
    }
#endif
    CreatedTempIdentity() = default;
    CreatedTempIdentity(const CreatedTempIdentity &) = delete;
    CreatedTempIdentity &operator=(const CreatedTempIdentity &) = delete;
};

#ifdef _WIN32
// Marks the file opened through `handle` for deletion. The deletion applies to
// that file object, so a name swapped in afterwards is not what gets deleted.
bool deleteThroughHandle(HANDLE handle, std::error_code &error) {
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    if (SetFileInformationByHandle(handle, FileDispositionInfo, &disposition,
                                   sizeof(disposition)) == 0) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }
    return true;
}

// Removes only the file this process created, through its handle on Windows or
// after a dev/inode identity check on POSIX.
void discardCreatedTemp(const std::filesystem::path &path, HANDLE handle) {
    std::error_code error;
    if (!deleteThroughHandle(handle, error))
        LOG_ERROR("Could not remove project temp file %s after a failed operation: %s",
                  path.string().c_str(), error.message().c_str());
}
#else
enum class NameCheck { Same, Different, Absent, Failed };

// Checks whether `path` still names the object `fd` refers to, by dev/inode.
// This is the most POSIX allows before unlink(), since there is no unlink-by-fd.
NameCheck checkNameMatchesOpened(const std::filesystem::path &path, int fd,
                                 std::error_code &error) {
    struct stat opened {};
    if (::fstat(fd, &opened) != 0) {
        error = std::error_code(errno, std::generic_category());
        return NameCheck::Failed;
    }
    struct stat named {};
    if (::lstat(path.c_str(), &named) != 0) {
        if (errno == ENOENT)
            return NameCheck::Absent;
        error = std::error_code(errno, std::generic_category());
        return NameCheck::Failed;
    }
    return named.st_dev == opened.st_dev && named.st_ino == opened.st_ino ? NameCheck::Same
                                                                          : NameCheck::Different;
}

// Removes only the file this process created, after confirming its name still
// refers to the same dev/inode. The window between that check and unlink() is a
// residual POSIX race.
void discardCreatedTemp(const std::filesystem::path &path, int fd) {
    std::error_code error;
    if (checkNameMatchesOpened(path, fd, error) != NameCheck::Same) {
        if (error)
            LOG_ERROR("Could not inspect project temp file %s after a failed operation: %s",
                      path.string().c_str(), error.message().c_str());
        return;
    }
    if (::unlink(path.c_str()) != 0)
        LOG_ERROR("Could not remove project temp file %s after a failed operation: %s",
                  path.string().c_str(),
                  std::error_code(errno, std::generic_category()).message().c_str());
}
#endif

void discardCreatedTemp(const std::filesystem::path &path, const CreatedTempIdentity &identity) {
#ifdef _WIN32
    // ReOpenFile binds cleanup to this object, not whatever object its old name now refers to.
    const HANDLE cleanup_handle =
        ReOpenFile(identity.handle, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                   FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS);
    if (cleanup_handle == INVALID_HANDLE_VALUE) {
        const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
        LOG_ERROR("Could not reopen project temp file %s for cleanup: %s", path.string().c_str(),
                  error.message().c_str());
        return;
    }
    std::error_code error;
    if (!deleteThroughHandle(cleanup_handle, error))
        LOG_ERROR("Could not remove project temp file %s after a failed operation: %s",
                  path.string().c_str(), error.message().c_str());
    CloseHandle(cleanup_handle);
#else
    if (identity.fd != -1)
        discardCreatedTemp(path, identity.fd);
#endif
}

// Creates `path` only if no entry exists there, without following a link. Returns
// nullptr on failure with `error` set. `name_taken` is set only when the name
// already exists. `identity` retains the created object for failure cleanup.
FILE *openExclusiveProjectTemp(const std::filesystem::path &path, bool &name_taken,
                               std::error_code &error, CreatedTempIdentity &identity) {
    name_taken = false;
    error.clear();
#ifdef _WIN32
    // BACKUP_SEMANTICS makes CREATE_NEW report an existing folder as taken, not ACCESS_DENIED.
    const HANDLE handle = CreateFileW(
        path.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD win_error = GetLastError();
        name_taken = win_error == ERROR_FILE_EXISTS || win_error == ERROR_ALREADY_EXISTS;
        error = std::error_code(static_cast<int>(win_error), std::system_category());
        return nullptr;
    }

    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_WRONLY | _O_BINARY);
    if (fd == -1) {
        error = std::error_code(errno, std::generic_category());
        discardCreatedTemp(path, handle);
        CloseHandle(handle);
        return nullptr;
    }
    FILE *stream = _fdopen(fd, "wb");
    if (!stream) {
        error = std::error_code(errno, std::generic_category());
        discardCreatedTemp(path, handle);
        _close(fd);
        return nullptr;
    }
    // Retain the same object with delete sharing; the writer handle still blocks swaps until
    // closed.
    const HANDLE cleanup_handle =
        ReOpenFile(handle, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                   FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS);
    if (cleanup_handle == INVALID_HANDLE_VALUE) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        discardCreatedTemp(path, handle);
        std::fclose(stream);
        return nullptr;
    }
    identity.handle = cleanup_handle;
    return stream;
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
    if (fd == -1) {
        error = std::error_code(errno, std::generic_category());
        name_taken = errno == EEXIST;
        return nullptr;
    }
    FILE *stream = ::fdopen(fd, "wb");
    if (!stream) {
        error = std::error_code(errno, std::generic_category());
        discardCreatedTemp(path, fd);
        ::close(fd);
        return nullptr;
    }
    const int cleanup_fd = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (cleanup_fd == -1) {
        error = std::error_code(errno, std::generic_category());
        discardCreatedTemp(path, fd);
        std::fclose(stream);
        return nullptr;
    }
    identity.fd = cleanup_fd;
    return stream;
#endif
}

// Test seam: announces the temp entry just before a failed save removes it.
void runBeforeFailureCleanupHook(const std::filesystem::path &temp) {
    if (ProjectSerializer::testHooks().beforeFailureCleanup)
        ProjectSerializer::testHooks().beforeFailureCleanup(temp);
}

// Test seam: runs once a stale entry is open, before it is checked or removed.
void runAfterStaleOpenHook(const std::filesystem::path &path) {
    if (ProjectSerializer::testHooks().afterStaleOpen)
        ProjectSerializer::testHooks().afterStaleOpen(path);
}

// Removes the leftover entry at `path` only if it is still the object that was
// checked. The entry is opened without following links. Windows deletes through
// that handle; POSIX confirms identity before unlink(), so a swap between that
// check and unlink() is a residual POSIX race.
StaleTempOutcome removeStaleProjectTemp(const std::filesystem::path &path, std::error_code &error) {
    error.clear();
    if (ProjectSerializer::testHooks().failStaleRemoval &&
        ProjectSerializer::testHooks().failStaleRemoval()) {
        error = std::make_error_code(std::errc::io_error);
        return StaleTempOutcome::Failed;
    }
#ifdef _WIN32
    // BACKUP_SEMANTICS lets a folder open so it is refused below, not failed with ACCESS_DENIED.
    const HANDLE handle =
        CreateFileW(path.c_str(), DELETE | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD win_error = GetLastError();
        if (win_error == ERROR_FILE_NOT_FOUND || win_error == ERROR_PATH_NOT_FOUND)
            return StaleTempOutcome::Absent;
        error = std::error_code(static_cast<int>(win_error), std::system_category());
        return StaleTempOutcome::Failed;
    }
    runAfterStaleOpenHook(path);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        CloseHandle(handle);
        return StaleTempOutcome::Failed;
    }
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        CloseHandle(handle);
        return StaleTempOutcome::Refused;
    }
    const bool deleted = deleteThroughHandle(handle, error);
    CloseHandle(handle);
    return deleted ? StaleTempOutcome::Removed : StaleTempOutcome::Failed;
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd == -1) {
        const int open_errno = errno;
        if (open_errno == ENOENT)
            return StaleTempOutcome::Absent;
        if (open_errno == ELOOP)
            return StaleTempOutcome::Refused;
        error = std::error_code(open_errno, std::generic_category());
        return StaleTempOutcome::Failed;
    }
    runAfterStaleOpenHook(path);
    struct stat opened {};
    if (::fstat(fd, &opened) != 0) {
        error = std::error_code(errno, std::generic_category());
        ::close(fd);
        return StaleTempOutcome::Failed;
    }
    if (!S_ISREG(opened.st_mode)) {
        ::close(fd);
        return StaleTempOutcome::Refused;
    }
    const NameCheck check = checkNameMatchesOpened(path, fd, error);
    ::close(fd);
    if (check == NameCheck::Absent)
        return StaleTempOutcome::Absent;
    if (check == NameCheck::Different)
        return StaleTempOutcome::Refused;
    if (check == NameCheck::Failed)
        return StaleTempOutcome::Failed;
    if (::unlink(path.c_str()) != 0) {
        error = std::error_code(errno, std::generic_category());
        return StaleTempOutcome::Failed;
    }
    return StaleTempOutcome::Removed;
#endif
}

} // namespace

ProjectSerializer::TestHooks &ProjectSerializer::testHooks() {
    static TestHooks hooks;
    return hooks;
}

namespace {

namespace fs = std::filesystem;

// The graph-scoped payload keys a GraphRecord carries (graph_record.h
// contract): shared by the v1 implicit-Main synthesis and v2 records.
constexpr const char *kGraphStateKeys[] = {"components",       "links",  "probe_pins",
                                           "network_analyzer", "groups", "graph_state"};
// The newest project format version this build writes. A load refuses a file
// whose integer version is above it (older and absent versions load as
// before); v2 detection uses the `graphs` key, not this value.
constexpr int kProjectVersion = 2;

namespace {

// A well-formed graph-record id: "g-" + exactly 8 lowercase hex digits —
// the shape mintGraphId() produces and the container store accepts in a
// manifest (file-name safety: no separators can appear).
bool validGraphId(const std::string &id) {
    if (id.size() != 10 || id[0] != 'g' || id[1] != '-')
        return false;
    return id.find_first_not_of("0123456789abcdef", 2) == std::string::npos;
}

bool graphIdTaken(const GraphCollection &collection, const std::string &id) {
    for (const GraphRecord &record : collection.graphs)
        if (record.id == id)
            return true;
    return false;
}

// A fresh stable graph-record id: "g-" + the first 8 hex digits of a new
// GUID, regenerated while any record in |collection| already holds it
// (TRS-99 follow-up 5). Every construction site calls this, so ids stay
// unique across renames, duplicates, deletes, and switches.
std::string mintGraphId(const GraphCollection &collection) {
    for (;;) {
        std::string guid = simulator::component_guid::generate();
        guid.erase(std::remove(guid.begin(), guid.end(), '-'), guid.end());
        const std::string candidate = "g-" + guid.substr(0, 8);
        if (!graphIdTaken(collection, candidate))
            return candidate;
    }
}

} // namespace

// --- S-param path containment (S1) -----------------------------------------
// Mirrors extension_manifest.cpp's resolveWithinRoot discipline: an S-param
// path read from an untrusted project file is only honored if its canonical
// form stays inside the project file's directory. Absolute paths outside the
// project dir, '..' traversal, and unresolvable paths are neutralized at the
// load boundary before any engine deserializes them.

bool containsParentTraversal(const fs::path &path) {
    for (const auto &part : path) {
        if (part == "..")
            return true;
    }
    return false;
}

// Resolve an S-param path from an untrusted project file against the project
// directory. Returns the canonical absolute path on success, or nullopt when
// the path must be neutralized (absolute outside the project dir, '..'
// traversal, or unresolvable).
std::optional<std::string> resolveSparamPath(const fs::path &project_dir,
                                             const std::string &input) {
    const fs::path p(input);
    if (p.empty())
        return std::nullopt;
    if (containsParentTraversal(p))
        return std::nullopt;

    const fs::path candidate = p.is_absolute() ? p : (project_dir / p);
    if (!pathWithinRoot(project_dir, candidate))
        return std::nullopt;

    std::error_code ec;
    const fs::path resolved = fs::weakly_canonical(candidate, ec);
    if (ec)
        return std::nullopt;
    return resolved.string();
}

// Load boundary: rewrite data-file path params in-place. Contained paths are
// resolved to their canonical absolute form (the engine loads them, and the
// save boundary re-relativizes them for round-trip). A path that escapes the
// project dir is neutralized to "" and logged. A sparam_states entry keeps its
// code with the empty path, so the engine reports that state invalid and never
// substitutes the ideal response or another state; no outside path reaches the engine.
void resolveSparamParams(nlohmann::json &params, const fs::path &project_dir) {
    for (const auto &slot : pathParameterSlots(params)) {
        nlohmann::json &value = *slot.value;
        const std::string input = value.get<std::string>();
        if (input.empty())
            continue;
        if (const auto resolved = resolveSparamPath(project_dir, input)) {
            value = *resolved;
            continue;
        }
        if (slot.state_entry)
            LOG_ERROR("sparam_states file rejected (outside project dir), state is invalid: %s",
                      input.c_str());
        else
            LOG_WARN("Project data-file path rejected (outside project dir): %s", input.c_str());
        value = "";
    }
}

// Visits the params object of every component in a graph record's state (graphToJson's shape).
template <typename Visit> void forEachRecordParams(nlohmann::json &state, Visit visit) {
    if (!state.is_object() || !state.contains("components") || !state["components"].is_array())
        return;
    for (auto &cj : state["components"])
        if (cj.is_object() && cj.contains("params") && cj["params"].is_object())
            visit(cj["params"]);
}
// Resolve relative engine paths against the process CWD (the engine's open-file
// behavior) before persisting project-contained references relative to project_dir.

// Save boundary: package every external model file before writing the project. This
// keeps agent and GUI saves on the same path and prevents a successful save from
// referring to data that the load boundary would later reject.
constexpr std::uintmax_t kMaxProjectDataFileBytes = 256ULL * 1024 * 1024;
constexpr std::uintmax_t kMaxProjectDataTotalBytes = 512ULL * 1024 * 1024;
constexpr std::size_t kMaxProjectDataFileCount = 256;

std::optional<std::uint64_t> projectDataHash(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::uint64_t hash = 14695981039346656037ULL;
    char buffer[8192];
    while (in) {
        in.read(buffer, sizeof(buffer));
        const auto count = in.gcount();
        for (std::streamsize i = 0; i < count; ++i) {
            hash ^= static_cast<unsigned char>(buffer[i]);
            hash *= 1099511628211ULL;
        }
    }
    if (!in.eof())
        return std::nullopt;
    return hash;
}
bool projectDataFilesEqual(const fs::path &left, const fs::path &right) {
    std::error_code ec;
    const auto left_size = fs::file_size(left, ec);
    if (ec)
        return false;
    const auto right_size = fs::file_size(right, ec);
    if (ec || left_size != right_size)
        return false;
    std::ifstream left_stream(left, std::ios::binary);
    std::ifstream right_stream(right, std::ios::binary);
    if (!left_stream || !right_stream)
        return false;
    char left_buffer[8192];
    char right_buffer[8192];
    while (true) {
        left_stream.read(left_buffer, sizeof(left_buffer));
        right_stream.read(right_buffer, sizeof(right_buffer));
        const std::streamsize left_count = left_stream.gcount();
        const std::streamsize right_count = right_stream.gcount();
        if (left_count != right_count ||
            !std::equal(left_buffer, left_buffer + left_count, right_buffer))
            return false;
        if (left_stream.eof() || right_stream.eof())
            return left_stream.eof() && right_stream.eof();
        if (!left_stream || !right_stream)
            return false;
    }
}

std::string safeProjectDataName(const fs::path &source) {
    std::string name = source.filename().string();
    for (char &ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (!(std::isalnum(c) || ch == '.' || ch == '_' || ch == '-'))
            ch = '_';
    }
    if (name.empty() || name == "." || name == "..")
        name = "model.dat";
    if (name.size() > 120)
        name.resize(120);
    return name;
}
fs::path uniqueProjectDataTempPath(const fs::path &destination) {
    static std::atomic<std::uint64_t> sequence{0};
    fs::path temp = destination;
    temp += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
            "-" + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
    return temp;
}

// True unless `path` is verified as a real directory. Refused: a symbolic link, a Windows reparse
// point (junction or mount point), and an entry whose attributes cannot be read. std::filesystem
// reports a junction as an ordinary directory, so is_symlink() alone would let a junction named
// rf_data send project data to another folder. Verification fails closed.
bool isUnverifiedProjectDataDirectory([[maybe_unused]] const fs::path &path,
                                      const fs::file_status &status) {
    if (fs::is_symlink(status))
        return true;
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes == INVALID_FILE_ATTRIBUTES ||
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return false;
#endif
}

// The rf_data directory of one save. Created when absent and recorded for rollback. Refused when it
// is a symlink, a junction or another reparse point, or is not a directory: std::filesystem reports
// a junction as an ordinary directory, so the attributes of the directory as given are checked.
bool ensureProjectDataDirectory(const fs::path &project_dir, ProjectDataSink &sink) {
    const fs::path data_dir = project_dir / "rf_data";
    std::error_code ec;
    const auto status = fs::symlink_status(data_dir, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        LOG_ERROR("Could not inspect project RF data directory: %s", ec.message().c_str());
        return false;
    }
    ec.clear();
    if (fs::exists(status)) {
        if (isUnverifiedProjectDataDirectory(data_dir, status) || !fs::is_directory(status)) {
            LOG_ERROR(
                "Could not preserve project RF data: rf_data is not a verified real directory");
            return false;
        }
        return true;
    }
    if (!fs::create_directory(data_dir, ec) || ec) {
        LOG_ERROR("Could not create project RF data directory: %s", ec.message().c_str());
        return false;
    }
    sink.created_directories.push_back(data_dir);
    return true;
}

// Counts one destination of |size| bytes against this save's budget: at most 256 unique files and
// 512 MiB in total, each at most 256 MiB. A destination this save already counted costs nothing
// more.
bool reserveProjectDataFile(ProjectDataSink &sink, const fs::path &destination, std::uintmax_t size,
                            const std::string &label) {
    if (size > kMaxProjectDataFileBytes) {
        LOG_ERROR("Could not preserve project RF data %s: file exceeds the 256 MiB limit",
                  label.c_str());
        return false;
    }
    if (std::find(sink.destinations.begin(), sink.destinations.end(), destination) !=
        sink.destinations.end())
        return true;
    if (sink.destinations.size() >= kMaxProjectDataFileCount ||
        size > kMaxProjectDataTotalBytes - sink.bytes) {
        LOG_ERROR("Could not preserve project RF data: save exceeds 256 files or 512 MiB total");
        return false;
    }
    sink.destinations.push_back(destination);
    sink.bytes += size;
    return true;
}

// The project-relative, forward-slashed form of |destination| under |project_dir|.
bool projectRelativeDataPath(const fs::path &project_dir, const fs::path &destination,
                             std::string &relative_out) {
    std::error_code ec;
    const fs::path canonical_root = fs::weakly_canonical(project_dir, ec);
    if (ec) {
        LOG_ERROR("Could not resolve project directory while packaging RF data: %s",
                  project_dir.string().c_str());
        return false;
    }
    const fs::path relative = fs::relative(destination, canonical_root, ec);
    if (ec) {
        LOG_ERROR("Could not relativize copied project RF data: %s", ec.message().c_str());
        return false;
    }
    relative_out = relative.generic_string();
    return true;
}

// Packages every data-file path a save names except the sparam_states entries, which the live
// packager has already moved into rf_data. A path inside the project folder is stored
// project-relative. An external file is copied into rf_data through a temp file and a hard link, so
// an existing copy is never overwritten.
bool packageExternalProjectData(nlohmann::json &root, const fs::path &project_dir,
                                ProjectDataSink &sink) {
    // V1 saves keep the graph payload at the file root; a v2 save moves it
    // under every record's `state`. Packaging must see both so external RF
    // data is relativized and copied no matter which shape toJson() produced.
    std::vector<nlohmann::json *> component_arrays;
    if (root.contains("graphs") && root["graphs"].is_array()) {
        for (auto &entry : root["graphs"]) {
            if (entry.is_object() && entry.contains("state") && entry["state"].is_object() &&
                entry["state"].contains("components") && entry["state"]["components"].is_array())
                component_arrays.push_back(&entry["state"]["components"]);
        }
    } else if (root.contains("components") && root["components"].is_array()) {
        component_arrays.push_back(&root["components"]);
    }
    if (component_arrays.empty())
        return true;
    std::error_code ec;
    const fs::path canonical_root = fs::weakly_canonical(project_dir, ec);
    if (ec) {
        LOG_ERROR("Could not resolve project directory while packaging RF data: %s",
                  project_dir.string().c_str());
        return false;
    }

    for (nlohmann::json *components : component_arrays) {
        for (auto &component : *components) {
            if (!component.is_object() || !component.contains("params") ||
                !component["params"].is_object())
                continue;
            for (const auto &slot : pathParameterSlots(component["params"])) {
                nlohmann::json &stored = *slot.value;
                const std::string value = stored.get<std::string>();
                if (value.empty())
                    continue;
                const fs::path original(value);
                const fs::path source =
                    original.is_absolute() ? original : (project_dir / original);
                const fs::file_status source_status = fs::symlink_status(source, ec);
                if (ec || fs::is_symlink(source_status) || !fs::is_regular_file(source_status)) {
                    LOG_ERROR(
                        "Could not preserve project RF data reference %s: expected a regular, "
                        "non-symlink file",
                        value.c_str());
                    return false;
                }
                const fs::path resolved = fs::weakly_canonical(source, ec);
                if (ec) {
                    LOG_ERROR("Could not resolve project RF data reference %s: %s", value.c_str(),
                              ec.message().c_str());
                    return false;
                }
                if (pathWithinRoot(canonical_root, resolved)) {
                    std::string relative;
                    if (!projectRelativeDataPath(project_dir, resolved, relative))
                        return false;
                    stored = relative;
                    continue;
                }

                const auto size = fs::file_size(resolved, ec);
                if (ec || size > kMaxProjectDataFileBytes) {
                    LOG_ERROR("Could not preserve project RF data reference %s: file is missing or "
                              "exceeds the 256 MiB limit",
                              value.c_str());
                    return false;
                }
                const auto hash = projectDataHash(resolved);
                if (!hash) {
                    LOG_ERROR("Could not read project RF data reference %s", value.c_str());
                    return false;
                }
                std::ostringstream filename;
                filename << std::hex << *hash << "-" << safeProjectDataName(resolved);
                const fs::path destination = project_dir / "rf_data" / filename.str();
                if (!reserveProjectDataFile(sink, destination, size, value) ||
                    !ensureProjectDataDirectory(project_dir, sink))
                    return false;
                const auto destination_status = fs::symlink_status(destination, ec);
                if (ec && ec != std::errc::no_such_file_or_directory) {
                    LOG_ERROR("Could not inspect project RF data destination: %s",
                              ec.message().c_str());
                    return false;
                }
                ec.clear();
                bool copied_now = false;
                if (fs::exists(destination_status)) {
                    if (fs::is_symlink(destination_status) ||
                        !fs::is_regular_file(destination_status) ||
                        projectDataHash(destination) != hash ||
                        !projectDataFilesEqual(resolved, destination)) {
                        LOG_ERROR("Could not preserve project RF data: destination collision at %s",
                                  destination.string().c_str());
                        return false;
                    }
                } else {
                    const fs::path temp = uniqueProjectDataTempPath(destination);
                    fs::copy_file(resolved, temp, fs::copy_options::none, ec);
                    if (ec) {
                        const std::string error = ec.message();
                        std::error_code rm_ec;
                        fs::remove(temp, rm_ec);
                        LOG_ERROR("Could not copy project RF data file %s: %s", value.c_str(),
                                  error.c_str());
                        return false;
                    }
                    if (projectDataHash(temp) != hash) {
                        fs::remove(temp, ec);
                        LOG_ERROR("Project RF data changed while it was being copied: %s",
                                  value.c_str());
                        return false;
                    }
                    fs::create_hard_link(temp, destination, ec);
                    if (ec) {
                        const std::string error = ec.message();
                        std::error_code rm_ec;
                        fs::remove(temp, rm_ec);
                        LOG_ERROR("Could not install project RF data file %s: %s", value.c_str(),
                                  error.c_str());
                        return false;
                    }
                    std::error_code rm_ec;
                    fs::remove(temp, rm_ec);
                    sink.created_files.push_back(destination);
                    copied_now = true;
                }
                std::string relative;
                if (!projectRelativeDataPath(project_dir, destination, relative))
                    return false;
                stored = relative;
                if (copied_now)
                    sink.saved_files.push_back(relative);
            }
        }
    }
    return true;
}

void removeCreatedProjectData(const std::vector<fs::path> &created_files,
                              const std::vector<fs::path> &created_directories) {
    for (const auto &file : created_files) {
        std::error_code ec;
        fs::remove(file, ec);
    }
    for (auto it = created_directories.rbegin(); it != created_directories.rend(); ++it) {
        std::error_code ec;
        fs::remove(*it, ec);
    }
}

// Checked conversion of a JSON integer to int. is_number_integer() alone
// only guarantees the value is stored as an integer type: a number_unsigned
// larger than INT_MAX (or a number_integer below INT_MIN) would silently
// truncate/wrap in get<int>(). Verify representability against int limits
// with the nlohmann signed/unsigned integer APIs before converting; returns
// nullopt for non-integers and out-of-range values (callers log and skip).
std::optional<int> checkedJsonInt(const nlohmann::json &j) {
    if (j.is_number_unsigned()) {
        const std::uint64_t v = j.get<std::uint64_t>();
        if (v <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            return static_cast<int>(v);
    } else if (j.is_number_integer()) {
        const std::int64_t v = j.get<std::int64_t>();
        if (v >= static_cast<std::int64_t>(std::numeric_limits<int>::min()) &&
            v <= static_cast<std::int64_t>(std::numeric_limits<int>::max()))
            return static_cast<int>(v);
    }
    return std::nullopt;
}

// nlohmann::json rejects a valid JSON number such as 1e400 when conversion
// to double overflows. Normalize such tokens only inside the isolated
// receiver_requirements value so its typed validator can report invalid fields.
// The scanner copies quoted strings verbatim.
std::string normalizeNonFiniteJsonNumbers(const std::string &text) {
    std::string normalized;
    normalized.reserve(text.size());
    bool in_string = false;
    bool escaped = false;
    for (std::size_t i = 0; i < text.size();) {
        const char ch = text[i];
        if (in_string) {
            normalized.push_back(ch);
            ++i;
            if (escaped)
                escaped = false;
            else if (ch == '\\')
                escaped = true;
            else if (ch == '"')
                in_string = false;
            continue;
        }
        if (ch == '"') {
            in_string = true;
            normalized.push_back(ch);
            ++i;
            continue;
        }

        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            std::size_t end = i;
            if (text[end] == '-')
                ++end;
            if (end < text.size() && text[end] == '0') {
                ++end;
            } else if (end < text.size() && text[end] >= '1' && text[end] <= '9') {
                do {
                    ++end;
                } while (end < text.size() && text[end] >= '0' && text[end] <= '9');
            } else {
                normalized.push_back(ch);
                ++i;
                continue;
            }
            if (end < text.size() && text[end] == '.') {
                ++end;
                const std::size_t fraction_start = end;
                while (end < text.size() && text[end] >= '0' && text[end] <= '9')
                    ++end;
                if (end == fraction_start) {
                    normalized.push_back(ch);
                    ++i;
                    continue;
                }
            }
            if (end < text.size() && (text[end] == 'e' || text[end] == 'E')) {
                ++end;
                if (end < text.size() && (text[end] == '+' || text[end] == '-'))
                    ++end;
                const std::size_t exponent_start = end;
                while (end < text.size() && text[end] >= '0' && text[end] <= '9')
                    ++end;
                if (end == exponent_start) {
                    normalized.push_back(ch);
                    ++i;
                    continue;
                }
            }

            const std::string token = text.substr(i, end - i);
            char *parsed_end = nullptr;
            const double value = std::strtod(token.c_str(), &parsed_end);
            if (parsed_end == token.c_str() + token.size() && !std::isfinite(value))
                normalized += "null";
            else
                normalized += token;
            i = end;
            continue;
        }

        normalized.push_back(ch);
        ++i;
    }
    return normalized;
}

std::optional<std::size_t> jsonStringEnd(const std::string &text, std::size_t start) {
    if (start >= text.size() || text[start] != '"')
        return std::nullopt;
    for (std::size_t i = start + 1; i < text.size(); ++i) {
        if (text[i] == '\\') {
            if (i + 1 >= text.size())
                return std::nullopt;
            ++i;
        } else if (text[i] == '"') {
            return i + 1;
        }
    }
    return std::nullopt;
}

bool isJsonWhitespace(char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; }

std::optional<std::size_t> jsonValueEnd(const std::string &text, std::size_t start) {
    if (start >= text.size())
        return std::nullopt;
    if (text[start] == '"')
        return jsonStringEnd(text, start);
    if (text[start] == '{' || text[start] == '[') {
        std::vector<char> closing;
        closing.push_back(text[start] == '{' ? '}' : ']');
        for (std::size_t i = start + 1; i < text.size(); ++i) {
            if (text[i] == '"') {
                const auto end = jsonStringEnd(text, i);
                if (!end)
                    return std::nullopt;
                i = *end - 1;
            } else if (text[i] == '{' || text[i] == '[') {
                closing.push_back(text[i] == '{' ? '}' : ']');
            } else if (text[i] == '}' || text[i] == ']') {
                if (closing.empty() || closing.back() != text[i])
                    return std::nullopt;
                closing.pop_back();
                if (closing.empty())
                    return i + 1;
            }
        }
        return std::nullopt;
    }

    std::size_t end = start;
    while (end < text.size() && !isJsonWhitespace(text[end]) && text[end] != ',' &&
           text[end] != ']' && text[end] != '}')
        ++end;
    return end == start ? std::nullopt : std::optional<std::size_t>(end);
}

std::string normalizeReceiverRequirementsOverflowNumbers(const std::string &text) {
    struct ValueRange {
        std::size_t begin;
        std::size_t end;
    };
    std::vector<ValueRange> values;
    std::size_t cursor = 0;
    // nlohmann accepts a leading UTF-8 BOM; keep it in the text and scan past it.
    if (text.compare(cursor, 3, "\xEF\xBB\xBF") == 0)
        cursor += 3;
    while (cursor < text.size() && isJsonWhitespace(text[cursor]))
        ++cursor;
    if (cursor >= text.size() || text[cursor++] != '{')
        return text;

    while (cursor < text.size()) {
        while (cursor < text.size() && isJsonWhitespace(text[cursor]))
            ++cursor;
        if (cursor < text.size() && text[cursor] == '}')
            break;
        const std::size_t key_start = cursor;
        const auto key_end = jsonStringEnd(text, key_start);
        if (!key_end)
            return text;
        std::string key;
        try {
            key = nlohmann::json::parse(text.substr(key_start, *key_end - key_start))
                      .get<std::string>();
        } catch (const nlohmann::json::exception &) {
            return text;
        }
        cursor = *key_end;
        while (cursor < text.size() && isJsonWhitespace(text[cursor]))
            ++cursor;
        if (cursor >= text.size() || text[cursor++] != ':')
            return text;
        while (cursor < text.size() && isJsonWhitespace(text[cursor]))
            ++cursor;

        const std::size_t value_start = cursor;
        const auto value_end = jsonValueEnd(text, value_start);
        if (!value_end)
            return text;
        if (key == "receiver_requirements" || key == "rf_budget")
            values.push_back({value_start, *value_end});
        cursor = *value_end;
        while (cursor < text.size() && isJsonWhitespace(text[cursor]))
            ++cursor;
        if (cursor < text.size() && text[cursor] == ',') {
            ++cursor;
            continue;
        }
        if (cursor < text.size() && text[cursor] == '}')
            break;
        return text;
    }

    if (values.empty())
        return text;
    std::string normalized = text;
    for (auto it = values.rbegin(); it != values.rend(); ++it) {
        const std::string value = text.substr(it->begin, it->end - it->begin);
        normalized.replace(it->begin, it->end - it->begin, normalizeNonFiniteJsonNumbers(value));
    }
    return normalized;
}

// Touchstone text of one loaded response: 50-ohm RI two-port data at max_digits10 precision,
// columns in the file's S11 S21 S12 S22 order, so reloading the text yields the same
// SParameterData. nullopt when the response cannot round-trip: unloaded, not two-port, or with a
// non-finite or non-increasing frequency grid.
std::optional<std::string> touchstoneRiText(const SParameterData &data) {
    const auto &freqs = data.freqs();
    const auto &params = data.params();
    if (!data.loaded() || data.numPorts() != 2 || params.size() != freqs.size())
        return std::nullopt;
    for (size_t i = 0; i < freqs.size(); ++i) {
        if (!std::isfinite(freqs[i]) || freqs[i] < 0.0 || (i > 0 && freqs[i] <= freqs[i - 1]))
            return std::nullopt;
        if (params[i].size() != 4)
            return std::nullopt;
        for (const auto &v : params[i])
            if (!std::isfinite(v.real()) || !std::isfinite(v.imag()))
                return std::nullopt;
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << "! Digital step attenuator state exported from loaded in-memory data\n";
    out << "# Hz S RI R 50\n";
    // The loader stores a two-port row-major (S11 S12 S21 S22); the file lists S11 S21 S12 S22.
    constexpr int kTouchstoneOrder[4] = {0, 2, 1, 3};
    for (size_t i = 0; i < freqs.size(); ++i) {
        out << freqs[i];
        for (const int k : kTouchstoneOrder)
            out << ' ' << params[i][k].real() << ' ' << params[i][k].imag();
        out << '\n';
        if (out.tellp() > static_cast<std::streamoff>(kMaxProjectDataFileBytes))
            return std::nullopt;
    }
    return out.str();
}

std::uint64_t fnv1aBytes(const std::string &bytes) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char c : bytes) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    return hash;
}

// Writes |bytes| to |destination| through a unique temp file and a hard link, so an existing file
// is never overwritten. An identical existing file is reused; a different one is a collision.
// |copied_now| reports whether this call created the file.
bool installGeneratedProjectData(const std::string &bytes, const fs::path &destination,
                                 const std::string &label, ProjectDataSink &sink,
                                 bool &copied_now) {
    std::error_code ec;
    const auto destination_status = fs::symlink_status(destination, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        LOG_ERROR("Could not inspect project RF data destination: %s", ec.message().c_str());
        return false;
    }
    ec.clear();
    copied_now = false;
    if (fs::exists(destination_status)) {
        if (fs::is_symlink(destination_status) || !fs::is_regular_file(destination_status)) {
            LOG_ERROR("Could not preserve project RF data: destination collision at %s",
                      destination.string().c_str());
            return false;
        }
        const auto size = fs::file_size(destination, ec);
        if (ec || size != bytes.size()) {
            LOG_ERROR("Could not preserve project RF data: destination collision at %s",
                      destination.string().c_str());
            return false;
        }
        std::ifstream in(destination, std::ios::binary);
        char buffer[8192];
        size_t offset = 0;
        while (in && offset < bytes.size()) {
            const auto count = std::min(sizeof(buffer), bytes.size() - offset);
            in.read(buffer, static_cast<std::streamsize>(count));
            if (in.gcount() != static_cast<std::streamsize>(count) ||
                !std::equal(buffer, buffer + count, bytes.data() + offset))
                break;
            offset += count;
        }
        if (offset != bytes.size()) {
            LOG_ERROR("Could not preserve project RF data: destination collision at %s",
                      destination.string().c_str());
            return false;
        }
        return true;
    }
    const fs::path temp = uniqueProjectDataTempPath(destination);
    bool name_taken = false;
    CreatedTempIdentity identity;
    FILE *out = openExclusiveProjectTemp(temp, name_taken, ec, identity);
    if (!out) {
        LOG_ERROR("Could not create project RF data temp for %s: %s", label.c_str(),
                  ec.message().c_str());
        return false;
    }
    bool written = std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
    if (written && (std::fflush(out) != 0 || std::ferror(out) != 0))
        written = false;
    if (std::fclose(out) != 0)
        written = false;
    if (!written) {
        discardCreatedTemp(temp, identity);
        LOG_ERROR("Could not write project RF data for %s", label.c_str());
        return false;
    }
    fs::create_hard_link(temp, destination, ec);
    discardCreatedTemp(temp, identity);
    if (ec) {
        LOG_ERROR("Could not install project RF data for %s: %s", label.c_str(),
                  ec.message().c_str());
        return false;
    }
    sink.created_files.push_back(destination);
    copied_now = true;
    return true;
}

// The GUID of graph node |node_id|, or empty when the graph holds no such node.
std::string nodeGuid(const NodeGraphEngine &graph, int node_id) {
    for (const auto &gn : graph.nodes())
        if (gn.node_id == node_id)
            return gn.guid;
    return {};
}

// The stable GUID a component record carries; empty when absent or not a stable GUID.
std::string jsonComponentGuid(const nlohmann::json &cj) {
    if (!cj.contains("guid") || !cj["guid"].is_string())
        return {};
    const std::string guid = cj["guid"].get<std::string>();
    return simulator::component_guid::isStable(guid) ? guid : std::string{};
}

// True for a digital step attenuator's component record.
bool isDsaRecord(const nlohmann::json &cj) {
    if (!cj.is_object() || !cj.contains("type") || !cj["type"].is_string())
        return false;
    const ComponentTypeDescriptor *desc =
        ComponentTypeRegistry::instance().findByProjectType(cj["type"].get<std::string>());
    return desc && desc->type == "digital_step_attenuator";
}

// Writes one digital step attenuator's loaded responses into rf_data from memory and points the
// matching sparam_states entries of |params| at the copies. |source| holds the responses: the live
// engine, or a scratch engine restored from a record's snapshot. Every entry must name a loaded
// two-port response.
bool packageDsaStates(nlohmann::json &params, const DigitalStepAttenuatorEngine &source,
                      const fs::path &project_dir, ProjectDataSink &sink,
                      LiveSparamRetarget &retarget) {
    if (!params.is_object() || !params.contains(kSparamStatesKey) ||
        !params[kSparamStatesKey].is_array())
        return true;
    const auto files = source.sparamStateFiles();
    for (auto &entry : params[kSparamStatesKey]) {
        std::optional<int> code;
        if (entry.is_object() && entry.contains("code"))
            code = checkedJsonInt(entry["code"]);
        if (!code) {
            LOG_ERROR("Could not preserve sparam_states data: an entry has no integer code");
            return false;
        }
        const auto file = std::find_if(files.begin(), files.end(),
                                       [&code](const auto &f) { return f.first == *code; });
        const SParameterData *data = file == files.end() ? nullptr : source.sparamStateData(*code);
        if (!data) {
            LOG_ERROR("Could not preserve sparam_states data: code %d has no loaded S-parameter "
                      "response",
                      *code);
            return false;
        }
        const auto text = touchstoneRiText(*data);
        if (!text) {
            LOG_ERROR("Could not preserve sparam_states data: code %d is not a loaded, lossless "
                      "2-port response",
                      *code);
            return false;
        }
        // Content-addressed name: identical responses share one copy, distinct ones never collide.
        std::ostringstream name;
        name << std::hex << fnv1aBytes(*text) << "-state.s2p";
        const fs::path leaf(name.str());
        const fs::path destination = project_dir / "rf_data" / leaf;
        if (!reserveProjectDataFile(sink, destination, text->size(), file->second) ||
            !ensureProjectDataDirectory(project_dir, sink))
            return false;
        bool copied_now = false;
        if (!installGeneratedProjectData(*text, destination, file->second, sink, copied_now))
            return false;
        std::string relative;
        if (!projectRelativeDataPath(project_dir, destination, relative))
            return false;
        retarget.paths[std::make_pair(*code, file->second)] = destination.generic_string();
        entry["sparam_filepath"] = relative;
        if (copied_now)
            sink.saved_files.push_back(relative);
    }
    return true;
}

// Packages the live graph's digital step attenuators. |components_json| aligns with |live|.
bool packageLiveComponents(nlohmann::json &components_json, std::span<IComponentEngine *const> live,
                           const fs::path &project_dir, ProjectDataSink &sink,
                           std::vector<LiveSparamRetarget> &retargets) {
    if (!components_json.is_array() || components_json.size() != live.size()) {
        LOG_ERROR("Could not preserve sparam_states data: the saved components do not match the "
                  "live graph");
        return false;
    }
    for (size_t i = 0; i < live.size(); ++i) {
        auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(live[i]);
        if (!dsa)
            continue;
        nlohmann::json &cj = components_json[i];
        if (!cj.is_object() || !cj.contains("params"))
            continue;
        const std::string guid = jsonComponentGuid(cj);
        if (guid.empty()) {
            LOG_ERROR("Could not preserve sparam_states data: a digital step attenuator has no "
                      "stable GUID");
            return false;
        }
        LiveSparamRetarget retarget;
        retarget.engine = dsa;
        retarget.guid = guid;
        if (!packageDsaStates(cj["params"], *dsa, project_dir, sink, retarget))
            return false;
        if (!retarget.paths.empty())
            retargets.push_back(std::move(retarget));
    }
    return true;
}

// Packages inactive loaded snapshots; never-visited records are read lazily on save.
bool packageRecordComponents(
    nlohmann::json &components_json, const GraphRecord &record, int record_index,
    const fs::path &project_dir, ProjectDataSink &sink, std::vector<LiveSparamRetarget> &retargets,
    std::map<std::string, std::shared_ptr<const FileBackedState>> &unvisited) {
    for (auto &cj : components_json) {
        if (!isDsaRecord(cj) || !cj.contains("params") || !cj["params"].is_object() ||
            !cj["params"].contains(kSparamStatesKey))
            continue;
        const std::string guid = jsonComponentGuid(cj);
        const auto snapshot = record.sparam_snapshots.find(guid);
        if (guid.empty()) {
            LOG_ERROR(
                "Could not preserve sparam_states data: an inactive graph component has no GUID");
            return false;
        }
        LiveSparamRetarget retarget;
        retarget.graph = std::make_shared<NodeGraphEngine>();
        retarget.owned = std::make_shared<DigitalStepAttenuatorEngine>(0, *retarget.graph);
        if (snapshot != record.sparam_snapshots.end() && snapshot->second) {
            retarget.owned->restoreFileBackedState(*snapshot->second);
        } else {
            const auto &originals = record.state.at("components");
            const auto original =
                std::find_if(originals.begin(), originals.end(), [&](const auto &item) {
                    return isDsaRecord(item) && jsonComponentGuid(item) == guid;
                });
            if (original == originals.end() || !original->contains("params"))
                return false;
            const auto &params = (*original)["params"];
            const std::string key = params.value(kSparamStatesKey, nlohmann::json::array()).dump();
            const auto found = unvisited.find(key);
            if (found != unvisited.end()) {
                retarget.owned->restoreFileBackedState(*found->second);
            } else {
                retarget.owned->deserialize(params);
                unvisited.emplace(key, retarget.owned->captureFileBackedState());
            }
        }
        retarget.engine = retarget.owned.get();
        retarget.guid = guid;
        retarget.record = record_index;
        if (!packageDsaStates(cj["params"], *retarget.engine, project_dir, sink, retarget))
            return false;
        retargets.push_back(std::move(retarget));
    }
    return true;
}

} // namespace

ProjectDocument::ProjectDocument(CircuitRuntime &runtime, GraphEditorActions &editor_actions,
                                 NodeGraphWidget &graph_widget, PFBViewManager &pfb_views,
                                 ReceiverRequirementsSet &receiver_requirements,
                                 RfBudget &rf_budget, bool &show_log, bool &show_spectrum,
                                 bool &show_properties, bool &show_node_editor,
                                 NetworkAnalyzerEngine &na_engine)
    : m_runtime(runtime), m_editor_actions(editor_actions), m_graph_widget(graph_widget),
      m_pfb_views(pfb_views), m_receiver_requirements(receiver_requirements),
      m_rf_budget(rf_budget), m_show_log(show_log), m_show_spectrum(show_spectrum),
      m_show_properties(show_properties), m_show_node_editor(show_node_editor),
      m_na_engine(na_engine) {}

const ComponentRegistry &ProjectDocument::components() const { return m_runtime.components(); }

const NodeGraphEngine &ProjectDocument::graph() const { return m_runtime.graph(); }

std::array<ProjectDocument::WindowFlag, 4> ProjectDocument::windowFlags() {
    return {{{"log", &m_show_log},
             {"spectrum_analyzer", &m_show_spectrum},
             {"properties", &m_show_properties},
             {"node_editor", &m_show_node_editor}}};
}

bool ProjectSerializer::save(const std::string &path, std::vector<std::string> *copied_data_files) {
    if (copied_data_files)
        copied_data_files->clear();
    const fs::path save_project_dir = fs::absolute(fs::path(path)).parent_path();
    nlohmann::json root = m_document.toJson({save_project_dir, true});
    // The file stem travels in the container manifest, not the document: the
    // document root is exactly what toJson() produces, so checkpoints and the
    // saved part share one byte shape (the old write-only "name" key is gone).

    // Every RF data copy of this save shares one budget and one rollback list.
    ProjectDataSink sink;
    std::vector<LiveSparamRetarget> retargets;
    const auto failSave = [&sink]() {
        removeCreatedProjectData(sink.created_files, sink.created_directories);
        return false;
    };
    if (!m_document.packageLiveSparamStates(root, save_project_dir, sink, retargets))
        return failSave();
    if (!packageExternalProjectData(root, save_project_dir, sink))
        return failSave();
    // The store serializes the root (dump(2)) and publishes it through the
    // atomic temp+rename path (issue #113). A failure here still rolls back
    // the RF data packaged above, so only the previous file remains (issue #77).
    if (!m_store->write(path, std::move(root)))
        return failSave();
    // Only a successful write moves the live engines and inactive records onto the copies.
    m_document.retargetLiveSparamStates(retargets);
    m_document.retargetPackagedData(onRetargetPackagedData, retargets);

    if (copied_data_files)
        *copied_data_files = std::move(sink.saved_files);
    for (const auto &copied : sink.created_files)
        LOG_INFO("Copied external project RF data to %s", copied.string().c_str());
    LOG_INFO("Saved project to %s", path.c_str());
    return true;
}

nlohmann::json ProjectDocument::toJson(const ProjectJsonOptions &options) {
    nlohmann::json root;
    // Single-graph projects keep the v1 top-level shape so every existing
    // consumer of the saved file (agent surfaces, checkpoints, external-data
    // packaging) stays byte-identical. Once a second record exists — or the
    // single record was renamed off the v1 implicit "Main" — the v2 shape
    // carries the collection; fromJson() discriminates on the `graphs` key,
    // never the version field.
    const bool v2 =
        m_collection.graphs.size() > 1 ||
        (m_collection.graphs.size() == 1 && m_collection.graphs[0].name != kDefaultGraphName);
    root["version"] = v2 ? 2 : 1;
    // Keep the id counter even without modes, so an id removed with the last mode is not reissued.
    if (!m_receiver_requirements.modes.empty() || m_receiver_requirements.next_mode_id > 1 ||
        !m_receiver_requirements.invalid_reason.empty())
        root["receiver_requirements"] = receiverRequirementsToJson(m_receiver_requirements);
    if (!m_rf_budget.empty())
        root["rf_budget"] = rfBudgetToJson(m_rf_budget);

    if (!v2) {
        // The live graph is the single graph of a v1 file. The graph-scoped keys
        // stay at the top level (v1 shape); later steps wrap this payload in
        // per-graph records. The record's id travels as graph_id so a load or
        // checkpoint revert keeps the identity a container manifest indexed by.
        root.update(graphToJson(options));
        if (!m_collection.graphs.empty())
            root["graph_id"] = m_collection.graphs[0].id;
    } else {
        // Capture the live circuit into its record first: a caller may have
        // edited since the last switch (the same rule duplicateGraph applies
        // when the active record is copied).
        m_collection.graphs[static_cast<size_t>(m_collection.active)].state =
            graphToJson(ProjectJsonOptions{});
        nlohmann::json graphs = nlohmann::json::array();
        for (const GraphRecord &record : m_collection.graphs) {
            // Records keep live, resolved paths; only the written copy goes project-relative.
            nlohmann::json state = record.state;
            if (options.sparam_root)
                forEachRecordParams(state, [&](nlohmann::json &params) {
                    relativizeSparamParams(params, *options.sparam_root);
                });
            graphs.push_back(nlohmann::json{
                {"id", record.id}, {"name", record.name}, {"state", std::move(state)}});
        }
        root["graphs"] = std::move(graphs);
        root["active_graph"] = m_collection.active;
    }

    // Window flags are shared with fromJson's optional validation and restore.
    if (options.window_state) {
        for (const auto &[key, member] : windowFlags())
            root["window_state"][key] = *member;
    }

    return root;
}

nlohmann::json ProjectDocument::graphToJson(const ProjectJsonOptions &options) {
    // Synchronize engine nodes before saving, including nodes added without a render frame.
    // gridPositionForSave() gates live reads to registered visible nodes; unregistered nodes
    // and collapsed members use the pan-independent grid cache or the origin.
    m_graph_widget.syncNodesFromEngine();

    nlohmann::json root;

    // Save components by iterating the registry
    nlohmann::json comps_arr = nlohmann::json::array();
    // S1: When provided, S-param paths are persisted relative to the project root.
    for (auto *comp : components().all()) {
        nlohmann::json cj;
        const auto *desc = ComponentTypeRegistry::instance().find(comp->type_name());
        cj["type"] = desc ? desc->project_type : "Unknown";
        cj["params"] = comp->serialize();
        if (options.sparam_root)
            relativizeSparamParams(cj["params"], *options.sparam_root);

        // Save node position in grid space; collapsed-group members are outside the imnodes pool.
        int nid = comp->graphNodeId();
        ImVec2 pos_n = m_graph_widget.gridPositionForSave(nid);
        cj["pos"]["x"] = pos_n.x;
        cj["pos"]["y"] = pos_n.y;

        // Save library part number if set
        for (const auto &gn : graph().nodes()) {
            if (gn.node_id != nid)
                continue;
            if (!gn.part_number.empty())
                cj["part_number"] = gn.part_number;
            // Glyph-only rotation (TRS-90): written only when non-zero.
            if (gn.rotation_quarters != 0)
                cj["rot"] = gn.rotation_quarters;
            // Footprint rotation (TRS-112): written only when non-zero, absent reads 0.
            if (gn.footprint_rotation_quarters != 0)
                cj["footprint_rot"] = gn.footprint_rotation_quarters;
            // The stable component identity (TRS-69). The file carries only
            // real generated GUIDs: a node whose GUID was never assigned
            // (only possible on a path outside creation and load) writes no
            // key, and the load-side migration assigns one.
            if (simulator::component_guid::isStable(gn.guid))
                cj["guid"] = gn.guid;
            break;
        }

        comps_arr.push_back(cj);
    }
    root["components"] = comps_arr;

    // Save links as component-index + port pairs (not raw pin IDs)
    nlohmann::json links_arr = nlohmann::json::array();
    // Build a map: pin_id → {comp_index, port, is_output}
    struct PinInfo {
        size_t comp;
        int port;
        bool is_output;
    };
    std::unordered_map<int, PinInfo> pin_map;
    for (size_t i = 0; i < components().size(); ++i) {
        auto *comp = components().all()[i];
        int nid = comp->graphNodeId();
        for (const auto &gn : graph().nodes()) {
            if (gn.node_id == nid) {
                for (size_t p = 0; p < gn.input_pin_ids.size(); ++p)
                    pin_map[gn.input_pin_ids[p]] = {i, (int)p, false};
                for (size_t p = 0; p < gn.output_pin_ids.size(); ++p)
                    pin_map[gn.output_pin_ids[p]] = {i, (int)p, true};
                break;
            }
        }
    }
    for (const auto &link : graph().links()) {
        auto from_it = pin_map.find(link.start_pin_id);
        auto to_it = pin_map.find(link.end_pin_id);
        if (from_it == pin_map.end() || to_it == pin_map.end())
            continue;
        nlohmann::json lj;
        lj["from"] = from_it->second.comp;
        lj["from_port"] = from_it->second.port;
        lj["to"] = to_it->second.comp;
        lj["to_port"] = to_it->second.port;
        links_arr.push_back(lj);
    }
    root["links"] = links_arr;

    // Save probes as component-index + port
    nlohmann::json probes_arr = nlohmann::json::array();
    for (int probe_pin : graph().probePins()) {
        auto it = pin_map.find(probe_pin);
        if (it != pin_map.end()) {
            nlohmann::json pj;
            pj["comp"] = it->second.comp;
            pj["port"] = it->second.port;
            pj["is_output"] = it->second.is_output;
            probes_arr.push_back(pj);
        }
    }
    root["probe_pins"] = probes_arr;

    // Save the singleton Network Analyzer instrument state: the four sweep
    // params plus Point A/B as {comp, port, is_output} pairs, using the same
    // pin_map machinery as probe_pins (the engine-level serialize() stores raw
    // pin ids, which are not portable across graph rebuilds on load).
    nlohmann::json na_json = m_na_engine.conversionSettings();
    na_json["start_freq_hz"] = m_na_engine.startFrequency();
    na_json["stop_freq_hz"] = m_na_engine.stopFrequency();
    na_json["points"] = m_na_engine.points();
    na_json["stimulus_power_dBm"] = m_na_engine.stimulusPower();
    na_json["noise_figure_mode"] =
        m_na_engine.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor ? "yfactor"
                                                                                         : "kt";
    na_json["source_enr_dB"] = m_na_engine.sourceEnrDb();
    const auto pin_as_comp_port = [&](int pin_id) -> nlohmann::json {
        auto it = pin_map.find(pin_id);
        if (it == pin_map.end())
            return nullptr;
        nlohmann::json pj;
        pj["comp"] = it->second.comp;
        pj["port"] = it->second.port;
        pj["is_output"] = it->second.is_output;
        return pj;
    };
    na_json["point_a"] = pin_as_comp_port(m_na_engine.pointAPin());
    na_json["point_b"] = pin_as_comp_port(m_na_engine.pointBPin());
    root["network_analyzer"] = na_json;

    // Save groups
    nlohmann::json groups_arr = nlohmann::json::array();
    // Build node_id → comp_index map
    std::unordered_map<int, size_t> nid_to_comp;
    for (size_t i = 0; i < components().size(); ++i)
        nid_to_comp[components().all()[i]->graphNodeId()] = i;

    for (const auto &g : graph().groups()) {
        nlohmann::json gj;
        gj["name"] = g.name;
        gj["collapsed"] = g.collapsed;
        gj["member_components"] = nlohmann::json::array();
        for (int member_nid : g.member_node_ids) {
            auto it = nid_to_comp.find(member_nid);
            if (it != nid_to_comp.end())
                gj["member_components"].push_back(it->second);
        }
        groups_arr.push_back(gj);
    }
    root["groups"] = groups_arr;

    // Graph state counters (for later additions)
    root["graph_state"]["next_component_id"] = m_runtime.nextComponentId();

    return root;
}

bool ProjectSerializer::load(const std::string &path) {
    m_document.beginLoadAttempt();
    // S1: the project file's directory is the containment root for S-param
    // paths referenced from this project.
    const fs::path project_dir = fs::absolute(fs::path(path)).parent_path();
    std::optional<nlohmann::json> root = m_store->read(path);
    if (!root) {
        // A container whose parts are missing, mismatched, or corrupt runs
        // the resetting fail-closed contract (issue #113): the file cannot
        // restore a coherent project, so the live one must not keep it as a
        // save target, and the destroyed project's identity goes with it. An
        // unreadable file or a refused format/version keeps both.
        const bool structural = m_store->lastReadRequiresReset();
        if (structural)
            m_document.resetForFailedLoad();
        m_store->finishLoad(structural ? StoreLoadOutcome::Reset : StoreLoadOutcome::Rejected);
        return false;
    }
    const bool restored = m_document.fromJson(std::move(*root), {project_dir, true}, path);
    m_store->finishLoad(restored                     ? StoreLoadOutcome::Restored
                        : m_document.lastLoadReset() ? StoreLoadOutcome::Reset
                                                     : StoreLoadOutcome::Rejected);
    return restored;
}

bool ProjectSerializer::reload(const std::string &path) {
    m_document.beginLoadAttempt();
    // S1, as in load(): the project file's directory is the containment
    // root, so an adopted part's relative data-file paths resolve there.
    const fs::path project_dir = fs::absolute(fs::path(path)).parent_path();
    std::optional<nlohmann::json> root = m_store->readForReload(path);
    if (!root) {
        // A reload never resets (TRS-99 follow-up 8): a missing, torn, or
        // corrupt part, a refused format/version gate, or an unreadable
        // file leaves the live project and its save target untouched. The
        // read logged the offending part.
        m_store->finishLoad(StoreLoadOutcome::Rejected);
        return false;
    }
    if (!m_document.validateReloadRoot(*root, path)) {
        // The pre-validation gate refused a payload (the read's log named
        // the part): nothing was restored, nothing is reset.
        m_store->finishLoad(StoreLoadOutcome::Rejected);
        return false;
    }
    const bool restored = m_document.fromJson(std::move(*root), {project_dir, true}, path);
    // The adopted digests commit on Restored, so the next save does not
    // warn about content this reload deliberately took from disk.
    m_store->finishLoad(restored                     ? StoreLoadOutcome::Restored
                        : m_document.lastLoadReset() ? StoreLoadOutcome::Reset
                                                     : StoreLoadOutcome::Rejected);
    return restored;
}

bool ProjectDocument::validateGraphPayload(const nlohmann::json &payload, const std::string &path) {
    // Validate optional graph-section shapes before resetting any state: a
    // wrong-shaped section (e.g. "components": 5) must fail the load cleanly
    // instead of throwing mid-restore. Missing fields and explicit nulls keep
    // their existing defaults.
    const auto require_array = [&](const char *key) -> bool {
        if (payload.contains(key) && !payload[key].is_null() && !payload[key].is_array()) {
            LOG_ERROR("Invalid project file %s: '%s' must be an array", path.c_str(), key);
            return false;
        }
        return true;
    };
    const auto require_object = [&](const char *key) -> bool {
        if (payload.contains(key) && !payload[key].is_null() && !payload[key].is_object()) {
            LOG_ERROR("Invalid project file %s: '%s' must be an object", path.c_str(), key);
            return false;
        }
        return true;
    };
    return require_array("components") && require_array("links") && require_array("probe_pins") &&
           require_array("groups") && require_object("network_analyzer") &&
           require_object("graph_state");
}

bool ProjectDocument::windowStateShapeOk(const nlohmann::json &root, const std::string &label) {
    if (!root.contains("window_state") || root["window_state"].is_null())
        return true;
    const auto &ws = root["window_state"];
    for (const auto &flag : windowFlags()) {
        const char *key = flag.first;
        if (ws.contains(key) && !ws[key].is_boolean()) {
            LOG_ERROR("Invalid project file %s: 'window_state.%s' must be a boolean", label.c_str(),
                      key);
            return false;
        }
    }
    return true;
}

bool ProjectDocument::validateReloadRoot(const nlohmann::json &root, const std::string &label) {
    // The reload gate runs entirely before fromJson() and covers every path
    // fromJson() could reset on: the root-object gate, both window_state
    // gates (object shape, then the field-level booleans), then
    // validateRecordForSwitch() over every graph record (the v1 root itself
    // for a single-file document) — so a bad external edit refuses with the
    // live project intact (TRS-99 follow-up 8). A root shape fromJson()
    // rejects with a pre-reset throw (a non-array graphs key, a bad
    // active_graph index) is deliberately left to that throw: it keeps the
    // live project too, and duplicating it here would drift from the loader.
    if (!root.is_object()) {
        LOG_ERROR("Reload of %s: root is not a JSON object", label.c_str());
        return false;
    }
    // fromJson's issue #113 shape gate resets the live project when
    // window_state is present, non-null, and not an object — refuse it here
    // so a reload can never reach that reset (reload always validates as a
    // file load, window_state = true).
    if (root.contains("window_state") && !root["window_state"].is_null() &&
        !root["window_state"].is_object()) {
        LOG_ERROR("Invalid project file %s: 'window_state' must be an object", label.c_str());
        return false;
    }
    if (!windowStateShapeOk(root, label))
        return false;
    if (root.contains("graphs")) {
        if (!root["graphs"].is_array())
            return true; // fromJson's pre-reset throw owns it
        for (size_t i = 0; i < root["graphs"].size(); ++i) {
            const auto &entry = root["graphs"][i];
            if (!entry.is_object() || !entry.contains("state") || !entry["state"].is_object())
                continue; // null/absent state restores as empty; bad shapes throw pre-reset
            std::string id = "?";
            if (entry.contains("id") && entry["id"].is_string())
                id = entry["id"].get<std::string>();
            if (!validateRecordForSwitch(entry["state"], label + " (part 'graph:" + id + "')"))
                return false;
        }
        return true;
    }
    // v1: the root itself is the graph payload.
    return validateRecordForSwitch(root, label);
}

bool ProjectDocument::fromJson(nlohmann::json root, const ProjectJsonOptions &options,
                               const std::string &source_label) {
    m_last_load_reset = false;
    m_guids_migrated = false;
    const std::string &path = source_label;

    if (!root.is_object()) {
        LOG_ERROR("Invalid project file (root is not a JSON object): %s", path.c_str());
        return false;
    }

    try {
        // The version field is now read: a file whose major version is above
        // what this build writes cannot be interpreted safely, so refuse it
        // before any restoration (the version field is otherwise ignored —
        // v2 detection uses the `graphs` key). Absent or non-integer versions
        // keep loading, so hand-written files without one stay accepted.
        if (root.contains("version") && root["version"].is_number_integer()) {
            const int version = root["version"].get<int>();
            if (version > kProjectVersion) {
                LOG_ERROR("Project file %s has version %d, which is newer than this "
                          "build's format version %d",
                          path.c_str(), version, kProjectVersion);
                return false;
            }
        }
        // Detect v2 by the presence of the graphs key, not the version field
        // (fromJson never read "version"; old files keep loading unchanged).
        const bool v2 = root.contains("graphs");
        if (v2) {
            if (!root["graphs"].is_array())
                throw std::runtime_error("'graphs' must be an array");
            if (root["graphs"].empty())
                throw std::runtime_error("'graphs' must not be empty");
            for (const auto &entry : root["graphs"]) {
                if (!entry.is_object())
                    throw std::runtime_error("every graphs entry must be an object");
                if (!entry.contains("name") || !entry["name"].is_string())
                    throw std::runtime_error("every graphs entry must have a string 'name'");
                if (entry.contains("state") && !entry["state"].is_object() &&
                    !entry["state"].is_null())
                    throw std::runtime_error("graphs entry 'state' must be an object");
            }
            // active_graph indexes the records; missing keeps 0 (Main first).
            if (root.contains("active_graph") && !root["active_graph"].is_null()) {
                const auto active = checkedJsonInt(root["active_graph"]);
                if (!active || *active < 0 || static_cast<size_t>(*active) >= root["graphs"].size())
                    throw std::runtime_error("'active_graph' must index the graphs array");
            }
        }

        // The graph payload a v1 file restores is the root itself.
        int active_index = 0;
        if (v2 && root.contains("active_graph") && !root["active_graph"].is_null())
            active_index = checkedJsonInt(root["active_graph"]).value_or(0);
        nlohmann::json empty_state = nlohmann::json::object();
        const nlohmann::json &graph_payload =
            v2 ? (root["graphs"][static_cast<size_t>(active_index)].contains("state") &&
                          !root["graphs"][static_cast<size_t>(active_index)]["state"].is_null()
                      ? root["graphs"][static_cast<size_t>(active_index)]["state"]
                      : empty_state)
               : root;
        // window_state is app-level file state: its shape gate sits on the
        // root for both file shapes (issue #113 — a wrong-shaped section
        // resets to the empty state instead of leaving a stale save target).
        if (options.window_state && root.contains("window_state") &&
            !root["window_state"].is_null() && !root["window_state"].is_object()) {
            m_last_load_reset = true;
            reset();
            return false;
        }
        if (!validateGraphPayload(graph_payload, path)) {
            // A wrong-shaped graph section makes the file unusable. Reset to
            // the empty state a normal load would produce (regression tests
            // assert a fresh app ends with zero components), then fail. The
            // checks above ran before any reset, so restoration never sees a
            // partially validated file.
            m_last_load_reset = true;
            reset();
            return false;
        }

        // Field-level guards validate enabled window flags and graph counters
        // before reset so malformed scalars cannot discard the open project
        // (issue #113). This differs from a wrong top-level section, which
        // resets because no coherent project can be restored.
        const auto window_state_ok = [&]() -> bool {
            if (!options.window_state)
                return true;
            return windowStateShapeOk(root, path);
        };
        if (!window_state_ok() || !validateRecordForSwitch(graph_payload, path)) {
            // Leave m_last_load_reset false: the live project and its current
            // save path are untouched, so the caller keeps them.
            return false;
        }

        m_last_load_reset = true;
        reset();
        // Build the collection after resetting any state: a v1 file reads as
        // one implicit "Main" record holding the whole graph payload; a v2 one
        // copies its records, with the payload coming from record state.
        // reset() seeds a single empty "Main" record for a fresh project, and
        // building before it would have that seed overwrite the loaded records.
        m_collection = GraphCollection{};
        if (v2) {
            for (const auto &entry : root["graphs"]) {
                GraphRecord record;
                record.name = entry["name"].get<std::string>();
                if (entry.contains("state") && !entry["state"].is_null())
                    record.state = entry["state"];
                // Every record resolves its S-param paths on load, not only the active one: a
                // switch restores a record without resolving it, and Save As packages it.
                if (options.sparam_root)
                    forEachRecordParams(record.state, [&](nlohmann::json &params) {
                        resolveSparamParams(params, *options.sparam_root);
                    });
                // A usable incoming id keeps the record's identity (a
                // container or a checkpoint round-trips it); anything else
                // mints a fresh one, like a component GUID without a stable
                // value (TRS-69). Legacy v2 files carry no id at all.
                if (entry.contains("id") && entry["id"].is_string()) {
                    const std::string id = entry["id"].get<std::string>();
                    if (validGraphId(id) && !graphIdTaken(m_collection, id))
                        record.id = id;
                }
                if (record.id.empty())
                    record.id = mintGraphId(m_collection);
                m_collection.graphs.push_back(std::move(record));
            }
            if (root.contains("active_graph") && !root["active_graph"].is_null())
                m_collection.active = active_index;
        } else {
            // The implicit Main record carries only the graph-scoped payload;
            // app-level sections (window_state, receiver_requirements,
            // rf_budget, version) stay on the root (graph_record.h contract).
            nlohmann::json payload = nlohmann::json::object();
            for (const char *key : kGraphStateKeys)
                if (root.contains(key))
                    payload[key] = root[key];
            GraphRecord record{kDefaultGraphName, std::move(payload)};
            if (root.contains("graph_id") && root["graph_id"].is_string()) {
                const std::string id = root["graph_id"].get<std::string>();
                if (validGraphId(id) && !graphIdTaken(m_collection, id))
                    record.id = id;
            }
            if (record.id.empty())
                record.id = mintGraphId(m_collection);
            m_collection.graphs.push_back(std::move(record));
        }

        // Inactive graphs stay inert until selected or saved.
        prepareInactiveRecordGuids();

        if (root.contains("receiver_requirements")) {
            m_receiver_requirements = receiverRequirementsFromJson(root["receiver_requirements"]);
            if (!m_receiver_requirements.invalid_reason.empty())
                LOG_WARN("Invalid receiver requirements in project file %s: %s", path.c_str(),
                         m_receiver_requirements.invalid_reason.c_str());
        }
        if (root.contains("rf_budget")) {
            m_rf_budget = rfBudgetFromJson(root["rf_budget"]);
            if (!m_rf_budget.invalid_reason.empty())
                LOG_WARN("Invalid RF budget in project file %s: %s", path.c_str(),
                         m_rf_budget.invalid_reason.c_str());
        }
        // Budget records name requirements mode ids. Keep the counter above each of them, so a
        // requirements section that lost its counter cannot reissue one.
        for (const RfBudgetModeRecord &record : m_rf_budget.modes) {
            if (record.mode_id < std::numeric_limits<std::uint32_t>::max() &&
                record.mode_id >= m_receiver_requirements.next_mode_id)
                m_receiver_requirements.next_mode_id = record.mode_id + 1;
        }

        if (options.window_state) {
            // Restore only when requested; absent flags keep the load default.
            auto &ws = root["window_state"];
            if (!ws.is_null()) {
                for (const auto &[key, member] : windowFlags())
                    *member = ws.contains(key) ? ws[key].get<bool>() : true;
            }
        }

        if (restoreGraphJson(graph_payload, options, path)) {
            LOG_INFO("Loaded project from %s", path.c_str());
            return true;
        }
        return false;
    } catch (const std::exception &e) {
        // Broadened from nlohmann::json::exception: any exception escaping
        // restoration (including non-JSON engine/container errors on
        // malformed input) is converted into a logged false result instead of
        // propagating. Deliberately not catch (...) — std::exception covers
        // the expected failure modes and keeps the failure observable.
        LOG_ERROR("Malformed project file %s: %s", path.c_str(), e.what());
        return false;
    }
}

bool ProjectDocument::restoreGraphJson(const nlohmann::json &payload,
                                       const ProjectJsonOptions &options, const std::string &path) {
    // Absent sections stay absent: const operator[] on a missing key is
    // undefined behavior (asserts), so every access goes through section().
    // A null returns falls through as an empty restore, matching the v1
    // "missing and null keep defaults" rule.
    static const nlohmann::json kNullSection;
    const auto section = [&](const char *key) -> const nlohmann::json & {
        return payload.contains(key) ? payload.at(key) : kNullSection;
    };

    // Map: type string → factory lambda
    std::vector<nlohmann::json::const_iterator> comp_order;
    const auto &comps = section("components");
    for (auto it = comps.begin(); it != comps.end(); ++it)
        comp_order.push_back(it);

    // Create components in saved order
    std::vector<int> new_node_ids;    // maps saved index → new graph node ID
    std::set<std::string> seen_guids; // stable GUIDs applied so far this load
    size_t comp_index = 0;
    for (const auto &it : comp_order) {
        auto &cj = *it;
        const size_t current_index = comp_index++;
        // One malformed component must not abort the whole load: validate
        // the record shape before any typed access (must be an object with
        // a string 'type' and, if present, object 'params'), log the saved
        // index, and skip it — new_node_ids keeps the saved-index → node
        // mapping intact with -1 so link/probe/group restoration stays in
        // step and valid sibling components still load.
        if (!cj.is_object() || !cj.contains("type") || !cj["type"].is_string()) {
            LOG_WARN("Skipping component %zu in project file %s: record must be an object "
                     "with a string 'type'",
                     current_index, path.c_str());
            new_node_ids.push_back(-1);
            continue;
        }
        if (cj.contains("params") && !cj["params"].is_object()) {
            LOG_WARN("Skipping component %zu in project file %s: 'params' must be an object",
                     current_index, path.c_str());
            new_node_ids.push_back(-1);
            continue;
        }
        const ComponentTypeDescriptor *desc = nullptr;
        IComponentEngine *comp = nullptr;
        try {
            std::string type = cj["type"].get<std::string>();
            // Absent 'params' keeps the existing behavior: operator[] yields
            // a JSON null, which the engine deserialize() treats as defaults.
            nlohmann::json params = cj["params"];

            desc = ComponentTypeRegistry::instance().findByProjectType(type);
            if (!desc) {
                LOG_WARN("Unknown component type in project file: %s", type.c_str());
                new_node_ids.push_back(-1);
                continue;
            }
            comp = m_runtime.createComponent(desc->create);
            // File loads pass their project directory as sparam_root and
            // neutralize escaping paths before deserialize sees the params.
            if (options.sparam_root)
                resolveSparamParams(params, *options.sparam_root);
            comp->deserialize(params);

            // Restore position. Malformed optional metadata must not abort
            // an otherwise valid component, so only read the numeric fields
            // when their shapes actually match. The position is always
            // applied (defaulting to the origin) so every loaded node is
            // registered in the imnodes pool — captureGridPositions() and
            // saveProject() read it back without asserting. The file carries
            // grid space, so the live pan cannot shift the restored graph.
            ImVec2 restored_pos(0.0f, 0.0f);
            if (cj.contains("pos") && cj["pos"].is_object()) {
                const auto &pos = cj["pos"];
                if (pos.contains("x") && pos["x"].is_number())
                    restored_pos.x = pos["x"].get<float>();
                if (pos.contains("y") && pos["y"].is_number())
                    restored_pos.y = pos["y"].get<float>();
            }
            ImNodes::EditorContextSet(m_graph_widget.context());
            ImNodes::SetNodeGridSpacePos(comp->graphNodeId(), restored_pos);

            // Restore library part number (only when it is a string)
            if (cj.contains("part_number") && cj["part_number"].is_string())
                m_editor_actions.setNodePartNumber(comp->graphNodeId(),
                                                   cj["part_number"].get<std::string>());

            // Restore the glyph rotation (TRS-90): absent or malformed reads 0.
            if (cj.contains("rot") && cj["rot"].is_number_integer())
                m_editor_actions.setNodeRotation(comp->graphNodeId(), cj["rot"].get<int>());

            // Restore the footprint rotation (TRS-112): absent or malformed reads 0.
            if (cj.contains("footprint_rot") && cj["footprint_rot"].is_number_integer())
                m_editor_actions.setNodeFootprintRotation(comp->graphNodeId(),
                                                          cj["footprint_rot"].get<int>());

            // Restore the stable component identity (TRS-69). A file GUID
            // applies verbatim; an absent, non-string, or malformed one mints
            // a fresh GUID and marks the load migrated, so the next save
            // persists the new identities. A duplicated stable GUID is left
            // as the file states it (the file is the truth) and warned once
            // per load; the matcher tolerates the leftover by falling back.
            std::string loaded_guid;
            if (cj.contains("guid") && cj["guid"].is_string())
                loaded_guid = cj["guid"].get<std::string>();
            if (simulator::component_guid::isStable(loaded_guid)) {
                if (!seen_guids.insert(loaded_guid).second)
                    LOG_WARN("Project file %s reuses component GUID %s; the diff falls "
                             "back to the heuristic for the second copy",
                             path.c_str(), loaded_guid.c_str());
                m_editor_actions.setNodeGuid(comp->graphNodeId(), loaded_guid);
            } else {
                m_editor_actions.setNodeGuid(comp->graphNodeId(),
                                             simulator::component_guid::generate());
                m_guids_migrated = true;
            }

            // Record the saved-index → node mapping only after every step
            // that can throw, so the saved index stays in step with the
            // file and the catch below pushes exactly one -1 per record.
            new_node_ids.push_back(comp->graphNodeId());
        } catch (const std::exception &e) {
            LOG_ERROR("Skipping malformed component %zu in project file %s: %s", current_index,
                      path.c_str(), e.what());
            // Exception-safe rollback: desc->create() already registered
            // the component (and its graph node) before nested
            // deserialization or metadata restoration threw. Remove the
            // partially created component so a malformed record is neither
            // counted nor linked while valid sibling components still load.
            // Component-bound views are synced by the app after load().
            if (comp)
                m_runtime.removeComponent(comp->graphNodeId());
            new_node_ids.push_back(-1);
        }
    }
    // Snapshot every loaded node's grid position before they can be dropped
    // from the imnodes pool: a collapsed group's members are never drawn, so
    // the widget needs this cache to render their block (issue #116).
    m_graph_widget.captureGridPositions();
    // After restoring all positions, inform the widget so subsequent
    // syncNodesFromEngine calls (e.g. from saveProject) don't reset them.
    m_graph_widget.markNodesRegistered();

    // Restore links (saved as component-index + port pairs). A malformed
    // entry is logged and skipped so one bad link cannot abort restoration
    // of the remaining links (and everything after them).
    const auto &saved_links = section("links");
    for (const auto &lj : saved_links) {
        bool malformed = !lj.is_object();
        if (malformed) {
            LOG_WARN("Skipping malformed link in project file %s: entry is not an object",
                     path.c_str());
            continue;
        }
        const auto index_field = [&](const char *key, int fallback) {
            if (lj.contains(key)) {
                if (const auto v = checkedJsonInt(lj[key]))
                    return *v;
                malformed = true;
                return fallback;
            }
            return fallback;
        };
        const int from_idx = index_field("from", -1);
        const int to_idx = index_field("to", -1);
        const int from_port = index_field("from_port", 0);
        const int to_port = index_field("to_port", 0);
        if (malformed) {
            LOG_WARN("Skipping malformed link in project file %s", path.c_str());
            continue;
        }
        if (from_idx < 0 || to_idx < 0 || static_cast<size_t>(from_idx) >= new_node_ids.size() ||
            static_cast<size_t>(to_idx) >= new_node_ids.size())
            continue;

        int from_node = new_node_ids[from_idx];
        int to_node = new_node_ids[to_idx];
        if (from_node < 0 || to_node < 0)
            continue;

        auto *from_comp = components().find(from_node);
        auto *to_comp = components().find(to_node);
        if (!from_comp || !to_comp)
            continue;

        const int start_pin = from_comp->outputPinId(from_port);
        const int end_pin = to_comp->inputPinId(to_port);
        if (start_pin >= 0 && end_pin >= 0 && !m_runtime.connect(start_pin, end_pin))
            LOG_WARN("Skipping invalid link in project file %s", path.c_str());
    }

    // Restore probes. Malformed entries are logged and skipped so valid
    // probes (and all later sections) still restore.
    const auto &saved_probes = section("probe_pins");
    for (const auto &pj : saved_probes) {
        bool malformed = !pj.is_object();
        if (malformed) {
            LOG_WARN("Skipping malformed probe in project file %s: entry is not an object",
                     path.c_str());
            continue;
        }
        const auto index_field = [&](const char *key, int fallback) {
            if (pj.contains(key)) {
                if (const auto v = checkedJsonInt(pj[key]))
                    return *v;
                malformed = true;
                return fallback;
            }
            return fallback;
        };
        const int comp_idx = index_field("comp", -1);
        const int port = index_field("port", 0);
        if (pj.contains("is_output") && !pj["is_output"].is_boolean())
            malformed = true;
        const bool is_output = pj.contains("is_output") && pj["is_output"].is_boolean()
                                   ? pj["is_output"].get<bool>()
                                   : true;
        if (malformed) {
            LOG_WARN("Skipping malformed probe in project file %s", path.c_str());
            continue;
        }
        // Resolve the saved component index through new_node_ids (the same
        // mapping the links and network-analyzer passes use) instead of the
        // compact registry: a component skipped earlier in the file must
        // not shift a later valid probe onto the wrong component or drop it
        // because the compacted registry has fewer entries.
        if (comp_idx < 0 || static_cast<size_t>(comp_idx) >= new_node_ids.size())
            continue;
        const int node_id = new_node_ids[static_cast<size_t>(comp_idx)];
        if (node_id < 0)
            continue; // saved index maps to a skipped/malformed record
        auto *comp = components().find(node_id);
        if (!comp)
            continue; // no component for this mapping; nothing to probe
        int pin = is_output ? comp->outputPinId(port) : comp->inputPinId(port);
        if (pin >= 0)
            m_editor_actions.addProbePin(pin);
    }

    // Restore the singleton Network Analyzer instrument state: the four
    // sweep params plus Point A/B {comp, port, is_output} pairs. Points
    // resolve through new_node_ids (like the links pass) so a skipped
    // component elsewhere in the file cannot shift the index mapping.
    // Absent keys keep the engine's current (default or last-set) value.
    const auto &saved_na = section("network_analyzer");
    m_na_engine.restoreConversionSettings(saved_na);
    if (!saved_na.is_null()) {
        // The payload validation guarantees 'network_analyzer' is an object; guard each
        // field so a wrong-typed value cannot abort restoration (absent
        // keys keep the engine's current value).
        const auto number_field = [&](const char *key, double fallback) {
            return saved_na.contains(key) && saved_na[key].is_number() ? saved_na[key].get<double>()
                                                                       : fallback;
        };
        m_na_engine.setStartFrequency(number_field("start_freq_hz", m_na_engine.startFrequency()));
        m_na_engine.setStopFrequency(number_field("stop_freq_hz", m_na_engine.stopFrequency()));
        // 'points' must be an integer representable in int: a fractional
        // value would silently truncate and an oversized integer would
        // wrap, so both leave the engine's current value untouched.
        if (saved_na.contains("points")) {
            if (const auto n = checkedJsonInt(saved_na["points"])) {
                m_na_engine.setPoints(*n);
            } else {
                LOG_WARN("Ignoring malformed 'points' in project file %s: expected an integer "
                         "within int range; keeping current value (%d)",
                         path.c_str(), m_na_engine.points());
            }
        }
        m_na_engine.setStimulusPower(
            number_field("stimulus_power_dBm", m_na_engine.stimulusPower()));
        m_na_engine.setSourceEnrDb(number_field("source_enr_dB", m_na_engine.sourceEnrDb()));
        if (saved_na.contains("noise_figure_mode") && saved_na["noise_figure_mode"].is_string()) {
            m_na_engine.setNoiseFigureMode(saved_na["noise_figure_mode"] == "yfactor"
                                               ? NetworkAnalyzerEngine::NoiseFigureMode::YFactor
                                               : NetworkAnalyzerEngine::NoiseFigureMode::kT);
        }
        const auto restore_point = [&](const nlohmann::json &pj,
                                       void (NetworkAnalyzerEngine::*set)(int)) {
            if (!pj.is_object())
                return; // unset point (saved as JSON null)
            bool malformed = false;
            const auto index_field = [&](const char *key, int fallback) {
                if (pj.contains(key)) {
                    if (const auto v = checkedJsonInt(pj[key]))
                        return *v;
                    malformed = true;
                    return fallback;
                }
                return fallback;
            };
            const int comp_idx = index_field("comp", -1);
            const int port = index_field("port", 0);
            if (pj.contains("is_output") && !pj["is_output"].is_boolean())
                malformed = true;
            const bool is_output = pj.contains("is_output") && pj["is_output"].is_boolean()
                                       ? pj["is_output"].get<bool>()
                                       : true;
            if (malformed) {
                LOG_WARN("Skipping malformed network analyzer point in project file %s",
                         path.c_str());
                return;
            }
            if (comp_idx < 0 || static_cast<size_t>(comp_idx) >= new_node_ids.size())
                return;
            const int node_id = new_node_ids[static_cast<size_t>(comp_idx)];
            if (node_id < 0)
                return;
            auto *comp = components().find(node_id);
            if (!comp)
                return;
            const int pin = is_output ? comp->outputPinId(port) : comp->inputPinId(port);
            if (pin >= 0)
                (m_na_engine.*set)(pin);
        };
        const nlohmann::json no_pin = nullptr;
        restore_point(saved_na.contains("point_a") ? saved_na["point_a"] : no_pin,
                      &NetworkAnalyzerEngine::setPointA);
        restore_point(saved_na.contains("point_b") ? saved_na["point_b"] : no_pin,
                      &NetworkAnalyzerEngine::setPointB);
    }

    // Restore groups. Malformed entries are logged and skipped so one bad
    // group cannot discard valid groups (or components restored earlier).
    const auto &saved_groups = section("groups");
    for (const auto &gj : saved_groups) {
        bool malformed = !gj.is_object();
        if (malformed) {
            LOG_WARN("Skipping malformed group in project file %s: entry is not an object",
                     path.c_str());
            continue;
        }
        std::string name = "Group";
        if (gj.contains("name")) {
            if (!gj["name"].is_string())
                malformed = true;
            else
                name = gj["name"].get<std::string>();
        }
        std::vector<int> member_ids;
        if (!gj.contains("member_components") || !gj["member_components"].is_array()) {
            malformed = true;
        } else {
            for (const auto &mj : gj["member_components"]) {
                const auto comp_idx = checkedJsonInt(mj);
                if (!comp_idx) {
                    malformed = true;
                    continue;
                }
                if (*comp_idx >= 0 && static_cast<size_t>(*comp_idx) < new_node_ids.size() &&
                    new_node_ids[*comp_idx] >= 0) {
                    member_ids.push_back(new_node_ids[*comp_idx]);
                }
            }
        }
        bool collapsed = true;
        if (gj.contains("collapsed")) {
            if (!gj["collapsed"].is_boolean())
                malformed = true;
            else
                collapsed = gj["collapsed"].get<bool>();
        }
        if (malformed) {
            LOG_WARN("Skipping malformed group in project file %s", path.c_str());
            continue;
        }
        if (member_ids.size() >= 2) {
            const int group_id = m_editor_actions.createGroup(name, member_ids);
            if (group_id >= 0)
                m_editor_actions.setGroupCollapsed(group_id, collapsed);
        }
    }
    // Rebuild derived group boundaries once, after all restored topology and groups exist.
    m_editor_actions.topologyChanged();

    // Restore the saved counter without losing IDs consumed during project
    // reconstruction. Pre-validation guarantees a present next_component_id
    // is a non-negative int, so no wrap or truncation is possible.
    const auto &gs = section("graph_state");
    if (!gs.is_null() && gs.contains("next_component_id")) {
        m_runtime.setNextComponentId(
            std::max(gs["next_component_id"].get<int>(), m_runtime.nextComponentId()));
    }
    return true;
}

void ProjectDocument::reset() {
    resetLiveGraph();
    m_receiver_requirements = {};
    m_rf_budget = {};
    // A fresh project starts with one empty "Main" record (the v1 implicit
    // graph), so the graph UI always has a graph to show and switch to.
    m_collection = GraphCollection{};
    GraphRecord seed{kDefaultGraphName, nlohmann::json::object()};
    seed.id = mintGraphId(m_collection);
    m_collection.graphs.push_back(std::move(seed));
    m_collection.active = 0;
}

bool ProjectDocument::packageLiveSparamStates(nlohmann::json &root, const fs::path &project_dir,
                                              ProjectDataSink &sink,
                                              std::vector<LiveSparamRetarget> &retargets) {
    const auto live = components().all();
    if (!root.contains("graphs") || !root["graphs"].is_array()) {
        if (!root.contains("components") || !root["components"].is_array())
            return true;
        return packageLiveComponents(root["components"], live, project_dir, sink, retargets);
    }
    nlohmann::json &graphs = root["graphs"];
    std::map<std::string, std::shared_ptr<const FileBackedState>> unvisited;
    for (size_t i = 0; i < graphs.size(); ++i) {
        if (!graphs[i].contains("state") || !graphs[i]["state"].contains("components") ||
            !graphs[i]["state"]["components"].is_array())
            continue;
        nlohmann::json &components_json = graphs[i]["state"]["components"];
        if (static_cast<int>(i) == m_collection.active) {
            if (!packageLiveComponents(components_json, live, project_dir, sink, retargets))
                return false;
        } else if (!packageRecordComponents(components_json, m_collection.graphs[i],
                                            static_cast<int>(i), project_dir, sink, retargets,
                                            unvisited)) {
            return false;
        }
    }
    return true;
}

void ProjectDocument::retargetLiveSparamStates(const std::vector<LiveSparamRetarget> &retargets) {
    for (const LiveSparamRetarget &retarget : retargets) {
        const auto copyOf = [&retarget](int code,
                                        const std::string &path) -> std::optional<std::string> {
            const auto it = retarget.paths.find(std::make_pair(code, path));
            if (it == retarget.paths.end())
                return std::nullopt;
            return it->second;
        };
        retarget.engine->retargetSParamStatePaths(copyOf);
        if (retarget.record < 0)
            continue;
        GraphRecord &record = m_collection.graphs[static_cast<size_t>(retarget.record)];
        record.sparam_snapshots[retarget.guid] = retarget.engine->captureFileBackedState();
        // The record payload names the copies too, so a later switch and Save As restore them.
        for (auto &cj : record.state["components"]) {
            if (jsonComponentGuid(cj) != retarget.guid || !cj.contains("params") ||
                !cj["params"].contains(kSparamStatesKey) ||
                !cj["params"][kSparamStatesKey].is_array())
                continue;
            for (auto &entry : cj["params"][kSparamStatesKey]) {
                if (!entry.is_object() || !entry.contains("code") ||
                    !entry.contains("sparam_filepath") || !entry["sparam_filepath"].is_string())
                    continue;
                const auto code = checkedJsonInt(entry["code"]);
                if (!code)
                    continue;
                if (const auto copy = copyOf(*code, entry["sparam_filepath"].get<std::string>()))
                    entry["sparam_filepath"] = *copy;
            }
        }
    }
}

void ProjectDocument::retargetPackagedData(
    const std::function<void(const DataPathRetarget &)> &on_retarget,
    const std::vector<LiveSparamRetarget> &retargets) {
    // History and its baseline describe the live graph, so only live copies rebase them. Two live
    // engines that map one (guid, code, path) to different copies leave it unmapped rather than
    // guess.
    std::map<std::tuple<std::string, int, std::string>, std::optional<std::string>> copies;
    for (const LiveSparamRetarget &retarget : retargets) {
        if (retarget.record >= 0)
            continue;
        for (const auto &[state_key, copy] : retarget.paths) {
            const auto [it, inserted] = copies.try_emplace(
                std::make_tuple(retarget.guid, state_key.first, state_key.second), copy);
            if (!inserted && it->second != copy)
                it->second.reset();
        }
    }
    if (copies.empty() || !on_retarget)
        return;
    on_retarget(
        [copies = std::move(copies)](const std::string &guid, int code,
                                     const std::string &path) -> std::optional<std::string> {
            const auto it = copies.find(std::make_tuple(guid, code, path));
            if (it == copies.end())
                return std::nullopt;
            return it->second;
        });
}

std::map<std::string, std::shared_ptr<const FileBackedState>>
ProjectDocument::captureLiveSparamSnapshots() {
    std::map<std::string, std::shared_ptr<const FileBackedState>> snapshots;
    for (IComponentEngine *comp : components().all()) {
        auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(comp);
        if (!dsa)
            continue;
        std::string guid = nodeGuid(graph(), comp->graphNodeId());
        if (!simulator::component_guid::isStable(guid) || snapshots.contains(guid)) {
            // A repeated GUID cannot name one record engine, so the later engine takes a fresh
            // identity.
            guid = simulator::component_guid::generate();
            (void)m_editor_actions.setNodeGuid(comp->graphNodeId(), guid);
        }
        snapshots.emplace(guid, dsa->captureFileBackedState());
    }
    return snapshots;
}

void ProjectDocument::restoreLiveSparamSnapshots(
    const std::map<std::string, std::shared_ptr<const FileBackedState>> &snapshots) {
    for (IComponentEngine *comp : components().all()) {
        auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(comp);
        if (!dsa)
            continue;
        const auto it = snapshots.find(nodeGuid(graph(), comp->graphNodeId()));
        if (it != snapshots.end())
            dsa->restoreFileBackedState(*it->second);
    }
}

SparamSnapshotsByGraph ProjectDocument::captureSparamSnapshotsByGraph() {
    SparamSnapshotsByGraph by_graph;
    for (size_t i = 0; i < m_collection.graphs.size(); ++i) {
        const GraphRecord &record = m_collection.graphs[i];
        // Only the active record is live; an inactive one shares its stored immutable snapshots,
        // and a record never visited yet has none (it reads its files on the next switch).
        by_graph[record.id] = static_cast<int>(i) == m_collection.active
                                  ? captureLiveSparamSnapshots()
                                  : record.sparam_snapshots;
    }
    return by_graph;
}

void ProjectDocument::restoreSparamSnapshotsByGraph(const SparamSnapshotsByGraph &snapshots) {
    for (size_t i = 0; i < m_collection.graphs.size(); ++i) {
        GraphRecord &record = m_collection.graphs[i];
        const auto it = snapshots.find(record.id);
        if (it == snapshots.end())
            continue;
        if (static_cast<int>(i) == m_collection.active)
            restoreLiveSparamSnapshots(it->second);
        else
            record.sparam_snapshots = it->second;
    }
}

void ProjectDocument::prepareInactiveRecordGuids() {
    for (size_t i = 0; i < m_collection.graphs.size(); ++i) {
        if (static_cast<int>(i) == m_collection.active)
            continue;
        GraphRecord &record = m_collection.graphs[i];
        record.sparam_snapshots.clear();
        if (!record.state.contains("components") || !record.state["components"].is_array())
            continue;
        // Each digital step attenuator gets a GUID unique within its record, so its snapshot is
        // unambiguous.
        std::set<std::string> seen;
        for (auto &cj : record.state["components"]) {
            if (!isDsaRecord(cj))
                continue;
            std::string guid = jsonComponentGuid(cj);
            if (guid.empty() || !seen.insert(guid).second) {
                guid = simulator::component_guid::generate();
                cj["guid"] = guid;
                seen.insert(guid);
                m_guids_migrated = true;
            }
        }
    }
}

void ProjectDocument::resetLiveGraph() {
    // Views hold engine references: drop them before the engines are destroyed.
    m_pfb_views.clear();
    m_runtime.clearComponentsAndResetIds();
    m_editor_actions.resetForProjectReplacement();

    // Clear the Network Analyzer's probe points too — otherwise a stale pin
    // id survives into the next project and can alias a newly allocated pin.
    m_na_engine.setPointA(-1);
    m_na_engine.setPointB(-1);
    m_na_engine.restoreConversionSettings(nullptr);

    m_graph_widget.clearPositionCache();
}

bool ProjectDocument::validateRecordForSwitch(const nlohmann::json &payload,
                                              const std::string &label) {
    if (!validateGraphPayload(payload, label))
        return false;
    // The field-level guards fromJson runs before its reset (issue #113): a
    // malformed scalar must not discard the open project — a load has no
    // coherent project to fall back to, and a graph switch has no fallback at
    // all (the live graph is about to be discarded).
    if (payload.contains("graph_state") && !payload["graph_state"].is_null()) {
        const auto &gs = payload["graph_state"];
        if (gs.contains("next_component_id")) {
            if (const auto v = checkedJsonInt(gs["next_component_id"]); !v || *v < 0) {
                LOG_ERROR("Invalid project file %s: 'graph_state.next_component_id' must be a "
                          "non-negative integer within int range",
                          label.c_str());
                return false;
            }
        }
    }
    // An inverted BPF/BSF band cannot be restored, and skipping that record would drop it
    // and its links, so the next save would write the loss. Refuse the file before any
    // reset: the live project and its save path are kept, like the checks above.
    if (!payload.contains("components") || !payload["components"].is_array())
        return true;
    const auto *filter_descriptor = ComponentTypeRegistry::instance().find("filter");
    size_t index = 0;
    for (const auto &cj : payload["components"]) {
        // Resolve the record the way the loader does: any name findByProjectType()
        // accepts for the filter descriptor, not only the project-type spelling.
        const bool is_filter =
            filter_descriptor && cj.is_object() && cj.contains("type") && cj["type"].is_string() &&
            ComponentTypeRegistry::instance().findByProjectType(cj["type"].get<std::string>()) ==
                filter_descriptor;
        if (is_filter && cj.contains("params") && cj["params"].is_object()) {
            // Same deserialize() the loader runs, on a scratch engine that is discarded.
            NodeGraphEngine scratch_graph;
            IdealFilterEngine scratch(0, scratch_graph);
            try {
                scratch.deserialize(cj["params"]);
            } catch (const std::invalid_argument &e) {
                LOG_ERROR("Invalid project file %s: component %zu: %s", label.c_str(), index,
                          e.what());
                return false;
            }
        }
        ++index;
    }
    return true;
}

bool ProjectDocument::switchGraph(const int target) {
    if (target < 0 || static_cast<size_t>(target) >= m_collection.graphs.size()) {
        LOG_ERROR("switchGraph: target %d is outside the %zu graph records", target,
                  m_collection.graphs.size());
        return false;
    }
    if (target == m_collection.active) {
        LOG_WARN("switchGraph: graph %d is already active", target);
        return false;
    }
    const nlohmann::json &target_state = m_collection.graphs[static_cast<size_t>(target)].state;
    // Validate the target before any capture or reset: restoreGraphJson() skips
    // malformed entries rather than failing, so a bad record would otherwise
    // leave the live runtime empty (and there is no reset-to-empty fallback).
    if (!validateRecordForSwitch(target_state, "graph switch"))
        return false;

    // The live graph is captured verbatim: sparam_root = nullopt keeps the
    // project-relative paths as stored, so restore never resolves them twice.
    auto &active_record = m_collection.graphs[static_cast<size_t>(m_collection.active)];
    active_record.sparam_snapshots = captureLiveSparamSnapshots();
    active_record.state = graphToJson(ProjectJsonOptions{});
    m_collection.active = target;

    // The epoch advances exactly once here, like a project replacement, so
    // agent checkpoints and measurement calls against the replaced circuit
    // report a stale epoch.
    const std::string source_label =
        "graph '" + m_collection.graphs[static_cast<size_t>(target)].name + "'";
    try {
        resetLiveGraph();
        if (!restoreGraphJson(target_state, ProjectJsonOptions{}, source_label)) {
            // Defensive: restoreGraphJson's per-entry faults log-and-skip, so
            // a payload that passed validateRecordForSwitch() should not reach
            // false. A failure here still must not report success.
            LOG_ERROR("Failed to restore graph record %d", target);
            return false;
        }
        restoreLiveSparamSnapshots(
            m_collection.graphs[static_cast<size_t>(target)].sparam_snapshots);
    } catch (const std::exception &e) {
        // Same policy as fromJson(): any exception escaping restoration is
        // converted into a logged false result instead of propagating out of
        // a bool-returning API. The live graph is empty after this (the
        // capture is safe in the record), but the switch reports failure.
        LOG_ERROR("Graph switch: failed to restore graph record %d: %s", target, e.what());
        return false;
    }
    return true;
}

namespace {
bool graphNameTaken(const GraphCollection &collection, const std::string &name) {
    for (const GraphRecord &record : collection.graphs)
        if (record.name == name)
            return true;
    return false;
}
} // namespace

bool ProjectDocument::addGraph(const std::string &name) {
    if (name.empty()) {
        LOG_ERROR("addGraph: a graph name must not be empty");
        return false;
    }
    if (graphNameTaken(m_collection, name)) {
        LOG_ERROR("addGraph: a graph named '%s' already exists", name.c_str());
        return false;
    }
    // New records hold a default payload: nothing has ever been captured into
    // them, so restoring one yields an empty live graph like a fresh project.
    GraphRecord record{name, nlohmann::json::object()};
    record.id = mintGraphId(m_collection);
    m_collection.graphs.push_back(std::move(record));
    return true;
}

bool ProjectDocument::renameGraph(const int target, const std::string &name) {
    if (target < 0 || static_cast<size_t>(target) >= m_collection.graphs.size()) {
        LOG_ERROR("renameGraph: target %d is outside the %zu graph records", target,
                  m_collection.graphs.size());
        return false;
    }
    if (name.empty()) {
        LOG_ERROR("renameGraph: a graph name must not be empty");
        return false;
    }
    if (graphNameTaken(m_collection, name)) {
        LOG_ERROR("renameGraph: a graph named '%s' already exists", name.c_str());
        return false;
    }
    m_collection.graphs[static_cast<size_t>(target)].name = name;
    return true;
}

bool ProjectDocument::duplicateGraph(const int target, const std::string &name) {
    if (target < 0 || static_cast<size_t>(target) >= m_collection.graphs.size()) {
        LOG_ERROR("duplicateGraph: target %d is outside the %zu graph records", target,
                  m_collection.graphs.size());
        return false;
    }
    if (name.empty()) {
        LOG_ERROR("duplicateGraph: a graph name must not be empty");
        return false;
    }
    if (graphNameTaken(m_collection, name)) {
        LOG_ERROR("duplicateGraph: a graph named '%s' already exists", name.c_str());
        return false;
    }
    if (target == m_collection.active) {
        // The live circuit is the record's current state: capture it so the
        // copy includes edits made since the last switch.
        auto &active_record = m_collection.graphs[static_cast<size_t>(target)];
        active_record.sparam_snapshots = captureLiveSparamSnapshots();
        active_record.state = graphToJson(ProjectJsonOptions{});
    }
    m_collection.graphs.push_back(m_collection.graphs[static_cast<size_t>(target)]);
    m_collection.graphs.back().name = name;
    // The copy is a new record: it gets its own identity, never the source's
    // (the copied id is still in the collection, so the helper regenerates).
    m_collection.graphs.back().id = mintGraphId(m_collection);
    return true;
}

bool ProjectDocument::removeGraph(const int target) {
    if (target < 0 || static_cast<size_t>(target) >= m_collection.graphs.size()) {
        LOG_ERROR("removeGraph: target %d is outside the %zu graph records", target,
                  m_collection.graphs.size());
        return false;
    }
    if (m_collection.graphs.size() == 1) {
        LOG_ERROR("removeGraph: the last graph record cannot be removed");
        return false;
    }
    m_collection.graphs.erase(m_collection.graphs.begin() + target);
    if (m_collection.active > target)
        --m_collection.active;
    else if (m_collection.active == target) {
        // The record the user was working on is gone and its live work is
        // discarded (the UI confirms before calling): the next record goes
        // live WITHOUT capturing the abandoned circuit — a capture would
        // resurrect the removed graph's work into a surviving record.
        const int next = m_collection.active < static_cast<int>(m_collection.graphs.size())
                             ? m_collection.active
                             : static_cast<int>(m_collection.graphs.size()) - 1;
        m_collection.active = next;
        const nlohmann::json &next_state = m_collection.graphs[static_cast<size_t>(next)].state;
        const std::string source_label =
            "graph '" + m_collection.graphs[static_cast<size_t>(next)].name + "'";
        try {
            resetLiveGraph();
            if (!restoreGraphJson(next_state, ProjectJsonOptions{}, source_label)) {
                LOG_ERROR("Failed to restore graph record %d after removing the active one", next);
                return false;
            }
            restoreLiveSparamSnapshots(
                m_collection.graphs[static_cast<size_t>(next)].sparam_snapshots);
        } catch (const std::exception &e) {
            // Same policy as switchGraph(): an exception escaping restoration
            // becomes a logged false instead of propagating out of a
            // bool-returning API. The live graph is empty afterwards; the
            // removed record's work is already discarded.
            LOG_ERROR("Graph removal: failed to restore graph record %d: %s", next, e.what());
            return false;
        }
    }
    return true;
}

// --- ContainerProjectStore -------------------------------------------------
// The container half of the persistence seam (project_store.h). The
// manifest at the target path is the commit point: it is prepared first
// through the same exclusive-create sibling "<path>.tmp" discipline the
// single-file save used (issue #113) — so a blocked target fails while the
// previous container is still complete — and renamed over the target only
// after the sidecar is written. It lives in this TU beside the temp-file
// helpers it uses and the packaging helpers the save glue above owns.

namespace {

// The container format constants (format, version ladder, graph part
// header) live in project_format.h: the Git History viewer reads the same
// ladder and must refuse exactly what this store refuses.
constexpr const char *kPartsFormat = "rf-simulator-parts";
constexpr const char *kJournalFormat = "rf-simulator-journal";
constexpr const char *kPartsSuffix = ".parts";
constexpr const char *kOwnershipFileName = "ownership.json";
constexpr const char *kJournalFileName = "journal.json";
constexpr const char *kDocumentPartId = "document";
constexpr const char *kDocumentFileName = "document.json";
// Per-graph parts (TRS-99 follow-up 5): one file per record under the
// sidecar's graphs/ directory, named by its stable id. The part id
// ("graph:<id>") is what the journal, the TestHooks seam, and every
// diagnostic call the file.
constexpr const char *kGraphsDirName = "graphs";
constexpr const char *kGraphPartIdPrefix = "graph:";

// App-level section parts (TRS-99 follow-up 6): receiver requirements and
// the RF budget each travel in their own envelope part beside the
// document. |key| is the document root key, the manifest key, the
// journal/TestHooks id, and the file stem. The payload nests under
// "payload" because both sections carry their own top-level "format" key
// (3 and 1) that a flat header would overwrite.
struct SectionPartSpec {
    const char *key;
    const char *format;
};
constexpr SectionPartSpec kSectionParts[] = {
    {"receiver_requirements", "rf-simulator-receiver-requirements"},
    {"rf_budget", "rf-simulator-rf-budget"},
};
constexpr int kSectionPartVersion = 1;

// The sidecar directory derived from the container path: "X.rfsim.parts".
fs::path containerPartsDir(const fs::path &container) {
    fs::path parts = container;
    parts += kPartsSuffix;
    return parts;
}

// Reads a project file's text under the 64 MiB cap. |what| names the file
// in every diagnostic ("project file", "part 'document'", ...).
std::optional<std::string> readProjectFileText(const fs::path &path, const std::string &what) {
    std::ifstream in(path);
    if (!in) {
        LOG_ERROR("Failed to open %s: %s", what.c_str(), path.string().c_str());
        return std::nullopt;
    }
    // Reject oversized files before parsing (e.g. a truncated or corrupted
    // file could otherwise balloon memory during parse).
    in.seekg(0, std::ios::end);
    const std::streamoff file_size = in.tellg();
    if (file_size > 64 * 1024 * 1024) {
        LOG_ERROR("%s too large to load (%lld bytes): %s", what.c_str(),
                  static_cast<long long>(file_size), path.string().c_str());
        return std::nullopt;
    }
    in.seekg(0, std::ios::beg);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Parses project JSON text, retrying with the receiver-requirements
// overflow-number recovery the single-file read used. |what| names the file.
std::optional<nlohmann::json> parseProjectJsonText(const std::string &source,
                                                   const std::string &what) {
    try {
        try {
            return nlohmann::json::parse(source);
        } catch (const nlohmann::json::exception &) {
            const std::string normalized = normalizeReceiverRequirementsOverflowNumbers(source);
            if (normalized == source)
                throw;
            return nlohmann::json::parse(normalized);
        }
    } catch (const nlohmann::json::exception &e) {
        LOG_ERROR("Invalid %s: %s", what.c_str(), e.what());
        return std::nullopt;
    }
}

// Reads, digests, and parses a declared part file: the open/cap failure, a
// sha256 mismatch against |expected_sha|, a parse failure, and non-object
// content all log with |label| named ("part 'graph:g-…'", ...) and return
// nullopt so the caller fails closed. Header checks stay with the caller:
// graph parts are flat, section parts are envelopes. With
// |adopt_externally_edited| a digest mismatch is the external edit being
// reloaded (TRS-99 follow-up 8): it logs an adoption INFO instead of a
// refusal, and the file's actual digest is written to |actual_sha| so the
// caller stages it as the recorded one. |actual_sha| is set (to the
// verified digest) on every path that returns an object.
std::optional<nlohmann::json>
readDeclaredPartObject(const fs::path &part_path, const std::string &label,
                       const std::string &container_path, const std::string &expected_sha,
                       bool adopt_externally_edited, std::string *actual_sha = nullptr) {
    const auto text = readProjectFileText(part_path, label);
    if (!text)
        return std::nullopt; // the open/cap failure above already names the part
    const std::string digest = simulator::sha256::hex(*text);
    if (digest != expected_sha) {
        if (!adopt_externally_edited) {
            LOG_ERROR("sha256 mismatch for %s of %s: manifest declares %s, file is %s "
                      "(interrupted or externally edited)",
                      label.c_str(), container_path.c_str(), expected_sha.c_str(), digest.c_str());
            return std::nullopt;
        }
        LOG_INFO("Adopting externally edited %s of %s: manifest sha256 %s, file is %s",
                 label.c_str(), container_path.c_str(), expected_sha.c_str(), digest.c_str());
    }
    if (actual_sha)
        *actual_sha = digest;
    auto parsed = parseProjectJsonText(*text, label);
    if (!parsed)
        return std::nullopt; // the parse failure above already names the part
    if (!parsed->is_object()) {
        LOG_ERROR("%s of %s is not a JSON object", label.c_str(), container_path.c_str());
        return std::nullopt;
    }
    return parsed;
}

// The parts directory's ownership marker: only a well-formed
// {"format": "rf-simulator-parts", "project_id": <non-empty>} counts, so a
// missing or foreign marker can never prove the directory is ours.
std::optional<nlohmann::json> readPartsOwnership(const fs::path &parts_dir) {
    const fs::path marker = parts_dir / kOwnershipFileName;
    const auto text = readProjectFileText(marker, "parts ownership marker");
    if (!text)
        return std::nullopt;
    auto ownership = parseProjectJsonText(*text, "parts ownership marker");
    if (!ownership || !ownership->is_object())
        return std::nullopt;
    if (!ownership->contains("format") || !(*ownership)["format"].is_string() ||
        (*ownership)["format"] != kPartsFormat)
        return std::nullopt;
    if (!ownership->contains("project_id") || !(*ownership)["project_id"].is_string() ||
        (*ownership)["project_id"].get<std::string>().empty())
        return std::nullopt;
    return ownership;
}

// The project_id of the container at |path|, or nullopt when the file is
// absent, a legacy single file, or not a readable container.
std::optional<std::string> readContainerProjectId(const fs::path &path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
        return std::nullopt;
    const auto text = readProjectFileText(path, "project file");
    if (!text)
        return std::nullopt;
    const auto manifest = parseProjectJsonText(*text, "project file");
    if (!manifest || !manifest->is_object() || !manifest->contains("format") ||
        !(*manifest)["format"].is_string() || (*manifest)["format"] != kContainerFormat)
        return std::nullopt;
    if (!manifest->contains("project_id") || !(*manifest)["project_id"].is_string() ||
        (*manifest)["project_id"].get<std::string>().empty())
        return std::nullopt;
    return (*manifest)["project_id"].get<std::string>();
}

// Writes |bytes| to <dir>/<name> through the sibling temp + rename
// discipline, consulting failContainerWrite(|id|) instead of the manifest's
// failWrite/failRename (the TestHooks contract in project_serializer.h):
// those two stay reserved for the target file so the issue #224 seams keep
// one meaning. Sets |created| when the target did not exist yet, so a failed
// save can remove only what it created.
bool writeContainerFile(const fs::path &dir, const std::string &name, const std::string &id,
                        const std::string &bytes, bool &created) {
    const fs::path target = dir / name;
    std::error_code exists_error;
    created = !fs::exists(target, exists_error);
    if (ProjectSerializer::testHooks().failContainerWrite &&
        ProjectSerializer::testHooks().failContainerWrite(id)) {
        LOG_ERROR("Failed to write project %s file: %s", id.c_str(), target.string().c_str());
        return false;
    }

    fs::path temp = target;
    temp += ".tmp";
    const std::string temp_str = temp.string();
    std::error_code temp_error;
    bool name_taken = false;
    CreatedTempIdentity temp_identity;
    FILE *out = openExclusiveProjectTemp(temp, name_taken, temp_error, temp_identity);
    if (!out && name_taken) {
        switch (removeStaleProjectTemp(temp, temp_error)) {
        case StaleTempOutcome::Removed:
        case StaleTempOutcome::Absent:
            out = openExclusiveProjectTemp(temp, name_taken, temp_error, temp_identity);
            break;
        case StaleTempOutcome::Refused:
            LOG_ERROR("Project temp path %s is not a regular file (a link, a folder, or replaced "
                      "during the check); refusing to write through it",
                      temp_str.c_str());
            return false;
        case StaleTempOutcome::Failed:
            LOG_ERROR("Could not remove stale project temp file %s: %s", temp_str.c_str(),
                      temp_error.message().c_str());
            return false;
        }
    }
    if (!out) {
        LOG_ERROR("Could not create project temp file %s: %s", temp_str.c_str(),
                  temp_error.message().c_str());
        return false;
    }

    bool write_ok = std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
    if (write_ok && (std::fflush(out) != 0 || std::ferror(out) != 0))
        write_ok = false;
    if (std::fclose(out) != 0)
        write_ok = false;
    if (!write_ok) {
        LOG_ERROR("Failed to write project %s file: %s", id.c_str(), temp_str.c_str());
        discardCreatedTemp(temp, temp_identity);
        return false;
    }
    // Never remove the target before rename: on failure the previous part is
    // intact (or, if this attempt had already replaced it, the new bytes are
    // caught by the manifest's sha256 on the next load).
    std::error_code ec;
    fs::rename(temp, target, ec);
    if (ec) {
        LOG_ERROR("Failed to replace project %s file %s: %s", id.c_str(), target.string().c_str(),
                  ec.message().c_str());
        discardCreatedTemp(temp, temp_identity);
        return false;
    }
    return true;
}

// True when |target| must be written: it is absent, unreadable, or holds
// different bytes than |bytes|. The compare is against the file on disk —
// never the manifest digest — so a save skips only genuinely unchanged
// parts and repairs a part edited behind the app's back (TRS-99 follow-up
// 5: a one-field edit rewrites one small file, nothing else).
bool partNeedsWrite(const fs::path &target, const std::string &bytes) {
    std::ifstream in(target, std::ios::binary);
    if (!in)
        return true;
    const std::string existing((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    return existing != bytes;
}

// Releases a Save As source's parts directory when — and only when — it is
// provably this project's: matching ownership, no journal (an interrupted
// save keeps its evidence), and a manifest that either does not exist (an
// orphan sidecar) or is a container declaring the same project_id. A legacy,
// unreadable, or foreign manifest cannot prove the pairing, so the directory
// stays. Best-effort: a failure logs and keeps it.
void releasePreviousParts(const fs::path &previous, const std::string &project_id,
                          const fs::path &target_parts) {
    std::error_code ec;
    const fs::path parts = containerPartsDir(previous);
    if (!fs::is_directory(parts, ec))
        return;
    // Never release the target's own sidecar: on a case-insensitive
    // filesystem a case-variant spelling of the previous path resolves to
    // the directory this save just wrote, and releasing it would delete the
    // project behind a save that reports success. On uncertainty (an
    // equivalence error) keep the directory.
    std::error_code equivalent_error;
    if (fs::equivalent(parts, target_parts, equivalent_error) || equivalent_error)
        return;
    const auto ownership = readPartsOwnership(parts);
    if (!ownership || (*ownership)["project_id"].get<std::string>() != project_id)
        return;
    if (fs::exists(parts / kJournalFileName, ec))
        return;
    if (fs::exists(previous, ec)) {
        const auto text = readProjectFileText(previous, "project file");
        const auto manifest =
            text ? parseProjectJsonText(*text, "project file") : std::optional<nlohmann::json>();
        if (!manifest || !manifest->is_object() || !manifest->contains("format") ||
            !(*manifest)["format"].is_string() || (*manifest)["format"] != kContainerFormat)
            return;
        if (!manifest->contains("project_id") || !(*manifest)["project_id"].is_string() ||
            (*manifest)["project_id"].get<std::string>() != project_id)
            return;
    }
    fs::remove_all(parts, ec);
    if (ec)
        LOG_WARN("Could not remove previous parts directory %s: %s", parts.string().c_str(),
                 ec.message().c_str());
}

} // namespace

bool ContainerProjectStore::write(const std::string &path, nlohmann::json root) {
    const fs::path target(path);
    const fs::path parts_dir = containerPartsDir(target);
    std::error_code ec;
    const bool parts_exist = fs::is_directory(parts_dir, ec);

    // Ownership gate (report §2.6: never adopt a foreign parts dir). The
    // sidecar at the target must be provably the one the container at that
    // path owns: a container that disagrees with its own sidecar is a copied
    // or edited directory, an identified project never overwrites a
    // different project's container, and a sidecar with no container at the
    // target (orphaned or copied) has no overwrite confirmation anywhere —
    // only its own owner, the store holding the matching identity, may
    // rewrite it. Refusals keep every byte at the target untouched.
    if (parts_exist) {
        const auto ownership = readPartsOwnership(parts_dir);
        if (!ownership) {
            LOG_ERROR("Refusing to save %s: the parts directory %s has no readable ownership "
                      "marker",
                      path.c_str(), parts_dir.string().c_str());
            return false;
        }
        const std::string echo = (*ownership)["project_id"].get<std::string>();
        const auto manifest_id = readContainerProjectId(target);
        if (manifest_id) {
            if (*manifest_id != echo) {
                LOG_ERROR("Refusing to save %s: the parts directory %s belongs to project %s, but "
                          "the container at the target declares project %s",
                          path.c_str(), parts_dir.string().c_str(), echo.c_str(),
                          manifest_id->c_str());
                return false;
            }
            if (m_project_id && *m_project_id != *manifest_id) {
                LOG_ERROR("Refusing to save %s: the parts directory %s belongs to project %s, not "
                          "this project (%s)",
                          path.c_str(), parts_dir.string().c_str(), echo.c_str(),
                          m_project_id->c_str());
                return false;
            }
        } else if (!(m_project_id && *m_project_id == echo)) {
            LOG_ERROR("Refusing to save %s: the parts directory %s belongs to project %s, but no "
                      "container at the target declares it",
                      path.c_str(), parts_dir.string().c_str(), echo.c_str());
            return false;
        }
    }

    // Assemble every byte up front: the manifest carries the document's
    // digest, so nothing may be written before all of it is known. The graph
    // records split out of the root first: each payload becomes its own part
    // file and the manifest indexes them in record order by stable id
    // (TRS-99 follow-up 5). A root without ids — an empty collection's v1
    // shape — keeps the pre-split layout: the whole root travels in
    // document.json and the read side loads it through the same path an
    // older container uses.
    struct GraphPart {
        std::string id;
        std::string name;
        std::string bytes;
        std::string sha;
    };
    std::vector<GraphPart> graph_parts;
    nlohmann::json manifest_graphs = nlohmann::json::array();
    std::string active_graph_id;
    const bool has_graphs_key = root.contains("graphs");
    const bool split_graphs =
        has_graphs_key || (root.contains("graph_id") && root["graph_id"].is_string());
    if (split_graphs) {
        std::vector<std::pair<std::string, nlohmann::json>> records; // id, payload
        std::vector<std::string> names;
        if (has_graphs_key) {
            // v2 shape: entries carry id, name, state; active_graph indexes them.
            if (!root["graphs"].is_array() || root["graphs"].empty()) {
                LOG_ERROR("Refusing to save %s: 'graphs' must be a non-empty array", path.c_str());
                return false;
            }
            if (!root.contains("active_graph") || !root["active_graph"].is_number_integer()) {
                LOG_ERROR("Refusing to save %s: 'active_graph' must index the graphs array",
                          path.c_str());
                return false;
            }
            const int active = root["active_graph"].get<int>();
            if (active < 0 || static_cast<size_t>(active) >= root["graphs"].size()) {
                LOG_ERROR("Refusing to save %s: 'active_graph' must index the graphs array",
                          path.c_str());
                return false;
            }
            std::set<std::string> seen_ids;
            for (const auto &entry : root["graphs"]) {
                if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
                    !entry.contains("name") || !entry["name"].is_string() ||
                    !entry.contains("state") || !entry["state"].is_object()) {
                    LOG_ERROR("Refusing to save %s: every graphs entry needs a string id, a "
                              "string name, and an object state",
                              path.c_str());
                    return false;
                }
                const std::string id = entry["id"].get<std::string>();
                if (!validGraphId(id)) {
                    LOG_ERROR("Refusing to save %s: malformed graph id '%s'", path.c_str(),
                              id.c_str());
                    return false;
                }
                if (!seen_ids.insert(id).second) {
                    LOG_ERROR("Refusing to save %s: duplicate graph id '%s'", path.c_str(),
                              id.c_str());
                    return false;
                }
                records.emplace_back(id, entry["state"]);
                names.push_back(entry["name"].get<std::string>());
            }
            active_graph_id = records[static_cast<size_t>(active)].first;
            root.erase("graphs");
            root.erase("active_graph");
        } else {
            // v1 shape: the single implicit "Main" record — its payload sits
            // at the top level and its id in graph_id.
            const std::string id = root["graph_id"].get<std::string>();
            if (!validGraphId(id)) {
                LOG_ERROR("Refusing to save %s: malformed graph_id '%s'", path.c_str(), id.c_str());
                return false;
            }
            nlohmann::json payload = nlohmann::json::object();
            for (const char *key : kGraphStateKeys) {
                if (root.contains(key))
                    payload[key] = root[key];
                root.erase(key);
            }
            root.erase("graph_id");
            records.emplace_back(id, std::move(payload));
            names.push_back(kDefaultGraphName);
            active_graph_id = id;
        }
        for (size_t i = 0; i < records.size(); ++i) {
            nlohmann::json part = records[i].second;
            part["format"] = kGraphPartFormat;
            part["version"] = kGraphPartVersion;
            part["id"] = records[i].first;
            GraphPart graph_part;
            graph_part.id = records[i].first;
            graph_part.name = names[i];
            graph_part.bytes = part.dump(2);
            graph_part.sha = simulator::sha256::hex(graph_part.bytes);
            manifest_graphs.push_back({{"id", graph_part.id},
                                       {"name", graph_part.name},
                                       {"file", target.filename().string() + kPartsSuffix + "/" +
                                                    kGraphsDirName + "/" + graph_part.id + ".json"},
                                       {"sha256", graph_part.sha}});
            graph_parts.push_back(std::move(graph_part));
        }
    }

    // App-level section parts (TRS-99 follow-up 6): each declared section
    // leaves the document root for its own envelope part — payload nested,
    // never flattened, because both sections carry their own "format" key —
    // and the manifest entry below is what read() looks for. A null value
    // stays in the document (it has always round-tripped there and fromJson
    // owns its diagnosis); an absent key means the section is empty and is
    // omitted entirely, like the pre-split optional root keys.
    struct SectionPart {
        std::string key;
        std::string bytes;
        std::string sha;
    };
    std::vector<SectionPart> section_parts;
    for (const auto &spec : kSectionParts) {
        if (!root.contains(spec.key) || root[spec.key].is_null())
            continue;
        nlohmann::json envelope = {{"format", spec.format},
                                   {"version", kSectionPartVersion},
                                   {"id", spec.key},
                                   {"payload", root[spec.key]}};
        root.erase(spec.key);
        SectionPart section_part;
        section_part.key = spec.key;
        section_part.bytes = envelope.dump(2);
        section_part.sha = simulator::sha256::hex(section_part.bytes);
        section_parts.push_back(std::move(section_part));
    }

    std::string document_bytes;
    try {
        document_bytes = root.dump(2);
    } catch (const std::exception &e) {
        LOG_ERROR("Could not serialize project %s: %s", path.c_str(), e.what());
        return false;
    }
    const std::string document_sha = simulator::sha256::hex(document_bytes);

    // Test-flow references (TRS-99 follow-up 7): the selection travels in
    // the manifest as flows[] — a reference, never a part, so the flow file
    // stays a plain .json where the user saved it. Inside the target's
    // folder the path stores relative with POSIX separators; outside it
    // stores absolute with non_portable, the file's own record that the
    // project is not relocatable as a unit. The form is re-derived against
    // |target| on every save, so Save As re-keys it.
    std::optional<nlohmann::json> manifest_flows;
    if (!m_flow_reference_path.empty()) {
        std::error_code flow_error;
        fs::path flow_path = fs::absolute(fs::path(m_flow_reference_path), flow_error);
        if (flow_error) {
            LOG_ERROR("Refusing to save %s: the selected flow path %s cannot be resolved: %s",
                      path.c_str(), m_flow_reference_path.c_str(), flow_error.message().c_str());
            return false;
        }
        flow_path = flow_path.lexically_normal();
        // The container owns every *.parts sidecar directory: Save As
        // releases the source sidecar with remove_all and a stale sweep
        // trims it, so a flow file inside one would be destroyed behind the
        // manifest's back (flows are references, never parts). Refuse before
        // anything is written — for any sidecar, not just the target's own.
        const std::string suffix = kPartsSuffix;
        for (fs::path ancestor = flow_path.parent_path();; ancestor = ancestor.parent_path()) {
            const std::string name = ancestor.filename().string();
            if (name.size() >= suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                LOG_ERROR("Refusing to save %s: the selected flow file %s lies inside the "
                          "sidecar directory %s, which the container owns and can remove; move "
                          "the flow file outside every .parts directory",
                          path.c_str(), flow_path.string().c_str(), ancestor.string().c_str());
                return false;
            }
            if (ancestor.empty() || ancestor == ancestor.root_path())
                break;
        }
        nlohmann::json entry = nlohmann::json::object();
        if (pathWithinRoot(target.parent_path(), flow_path)) {
            std::error_code relative_error;
            const fs::path relative = fs::relative(flow_path, target.parent_path(), relative_error);
            if (relative_error) {
                LOG_ERROR("Refusing to save %s: the flow file %s lies inside the project but its "
                          "relative path cannot be formed: %s",
                          path.c_str(), flow_path.string().c_str(),
                          relative_error.message().c_str());
                return false;
            }
            entry["file"] = relative.generic_string();
        } else {
            entry["file"] = flow_path.string();
            entry["non_portable"] = true;
        }
        manifest_flows = nlohmann::json::array({entry});
    }

    const std::string project_id =
        m_project_id ? *m_project_id : simulator::component_guid::generate();

    std::string manifest_bytes;
    std::string ownership_bytes;
    std::string journal_bytes;
    std::set<std::string> declared_sections;
    try {
        nlohmann::json manifest;
        manifest["format"] = kContainerFormat;
        manifest["version"] = kContainerVersion;
        manifest["project_id"] = project_id;
        manifest["name"] = target.stem().string();
        manifest["document"] = {
            {"file", target.filename().string() + kPartsSuffix + "/" + kDocumentFileName},
            {"sha256", document_sha}};
        for (const SectionPart &part : section_parts) {
            manifest[part.key] = {
                {"file", target.filename().string() + kPartsSuffix + "/" + part.key + ".json"},
                {"sha256", part.sha}};
            declared_sections.insert(part.key);
        }
        if (split_graphs) {
            manifest["graphs"] = manifest_graphs;
            manifest["active_graph"] = active_graph_id;
        }
        if (manifest_flows)
            manifest["flows"] = *manifest_flows;
        nlohmann::json ownership;
        ownership["format"] = kPartsFormat;
        ownership["version"] = kContainerVersion;
        ownership["project_id"] = project_id;
        nlohmann::json journal;
        journal["format"] = kJournalFormat;
        journal["version"] = kContainerVersion;
        journal["project_id"] = project_id;
        nlohmann::json journal_parts = nlohmann::json::array({kDocumentPartId});
        for (const SectionPart &part : section_parts)
            journal_parts.push_back(part.key);
        for (const GraphPart &part : graph_parts)
            journal_parts.push_back(std::string(kGraphPartIdPrefix) + part.id);
        journal["parts"] = std::move(journal_parts);
        manifest_bytes = manifest.dump(2);
        ownership_bytes = ownership.dump(2);
        journal_bytes = journal.dump(2);
    } catch (const std::exception &e) {
        LOG_ERROR("Could not serialize project %s: %s", path.c_str(), e.what());
        return false;
    }

    // TRS-99 follow-up 8: a declared part whose bytes on disk no longer match
    // the digest this store recorded at load or at its own last save was
    // edited outside the app. Default policy: warn, then overwrite — the
    // byte-skip below rewrites any part that differs from what this save
    // writes, and File > Reload Parts from Disk adopts the edit instead. A
    // part with no recorded digest (added since load, or a first container
    // save) has no baseline to compare. Detection runs before anything is
    // written, and only against a sidecar that already exists: a fresh
    // target has none of our parts to have been edited.
    if (parts_exist && !m_recorded_shas.empty()) {
        struct DeclaredPartFile {
            std::string id;
            std::string label;
            fs::path file;
            const std::string *bytes;
        };
        std::vector<DeclaredPartFile> declared_files;
        declared_files.push_back({kDocumentPartId, std::string("part '") + kDocumentPartId + "'",
                                  parts_dir / kDocumentFileName, &document_bytes});
        for (const SectionPart &part : section_parts)
            declared_files.push_back({part.key, std::string("part '") + part.key + "'",
                                      parts_dir / (part.key + ".json"), &part.bytes});
        for (const GraphPart &part : graph_parts)
            declared_files.push_back({std::string(kGraphPartIdPrefix) + part.id,
                                      std::string("part '") + kGraphPartIdPrefix + part.id + "'",
                                      parts_dir / kGraphsDirName / (part.id + ".json"),
                                      &part.bytes});
        for (const DeclaredPartFile &entry : declared_files) {
            const auto recorded = m_recorded_shas.find(entry.id);
            if (recorded == m_recorded_shas.end())
                continue;
            std::ifstream in(entry.file, std::ios::binary);
            if (!in) {
                LOG_WARN("%s of %s is missing on disk; this save recreates it", entry.label.c_str(),
                         path.c_str());
                continue;
            }
            const std::string existing((std::istreambuf_iterator<char>(in)),
                                       std::istreambuf_iterator<char>());
            if (existing == *entry.bytes)
                continue; // already what this save writes
            const std::string digest = simulator::sha256::hex(existing);
            if (digest != recorded->second)
                LOG_WARN("%s of %s was edited outside the app (recorded sha256 %s, file is %s); "
                         "this save overwrites it with the open project's version — use File > "
                         "Reload Parts from Disk to adopt the edit instead",
                         entry.label.c_str(), path.c_str(), recorded->second.c_str(),
                         digest.c_str());
        }
    }

    // 1. Secure the manifest temp before the sidecar is touched: a blocked
    //    target then fails while the previous container is still complete.
    fs::path temp = target;
    temp += ".tmp";
    const std::string temp_str = temp.string();
    std::error_code temp_error;
    bool name_taken = false;
    CreatedTempIdentity temp_identity;
    FILE *out = openExclusiveProjectTemp(temp, name_taken, temp_error, temp_identity);
    if (!out && name_taken) {
        switch (removeStaleProjectTemp(temp, temp_error)) {
        case StaleTempOutcome::Removed:
        case StaleTempOutcome::Absent:
            out = openExclusiveProjectTemp(temp, name_taken, temp_error, temp_identity);
            break;
        case StaleTempOutcome::Refused:
            LOG_ERROR("Project temp path %s is not a regular file (a link, a folder, or replaced "
                      "during the check); refusing to write through it",
                      temp_str.c_str());
            return false;
        case StaleTempOutcome::Failed:
            LOG_ERROR("Could not remove stale project temp file %s: %s", temp_str.c_str(),
                      temp_error.message().c_str());
            return false;
        }
    }
    if (!out) {
        LOG_ERROR("Could not create project temp file %s: %s", temp_str.c_str(),
                  temp_error.message().c_str());
        return false;
    }

    bool manifest_temp_open = true;
    bool created_parts_dir = false;
    bool created_ownership = false;
    bool created_document = false;
    bool created_journal = false;
    bool created_graphs_dir = false;
    std::vector<std::string> created_graph_parts;
    std::vector<std::string> created_section_parts;
    // Failure cleanup: drop the manifest temp through the identity-bound
    // path (beforeFailureCleanup observer included), remove the torn-save
    // journal, and remove the parts this attempt created. A part this
    // attempt overwrote keeps its new bytes — the previous manifest's
    // sha256 then fails that state closed on the next load.
    const auto fail_save = [&]() {
        if (manifest_temp_open) {
            runBeforeFailureCleanupHook(temp);
            discardCreatedTemp(temp, temp_identity);
            manifest_temp_open = false;
        }
        std::error_code cleanup_error;
        if (created_journal)
            fs::remove(parts_dir / kJournalFileName, cleanup_error);
        for (const std::string &id : created_graph_parts)
            fs::remove(parts_dir / kGraphsDirName / (id + ".json"), cleanup_error);
        if (created_graphs_dir)
            fs::remove(parts_dir / kGraphsDirName, cleanup_error); // succeeds only while empty
        if (created_document)
            fs::remove(parts_dir / kDocumentFileName, cleanup_error);
        for (const std::string &key : created_section_parts)
            fs::remove(parts_dir / (key + ".json"), cleanup_error);
        if (created_ownership)
            fs::remove(parts_dir / kOwnershipFileName, cleanup_error);
        if (created_parts_dir)
            fs::remove(parts_dir, cleanup_error); // succeeds only while empty
        // A part this attempt created is gone with the cleanup above: drop
        // its recorded digest too, so the retry never claims an external
        // actor removed it. Overwritten parts keep their new bytes and
        // their updated digests.
        for (const std::string &id : created_graph_parts)
            m_recorded_shas.erase(std::string(kGraphPartIdPrefix) + id);
        if (created_document)
            m_recorded_shas.erase(kDocumentPartId);
        for (const std::string &key : created_section_parts)
            m_recorded_shas.erase(key);
        return false;
    };

    // Write the manifest temp with the single-file save's rules and log
    // strings (failWrite seam), then close it: the rename comes after the
    // sidecar.
    bool write_ok = true;
    const bool injected_write_failure =
        ProjectSerializer::testHooks().failWrite && ProjectSerializer::testHooks().failWrite();
    if (injected_write_failure || std::fwrite(manifest_bytes.data(), 1, manifest_bytes.size(),
                                              out) != manifest_bytes.size()) {
        LOG_ERROR("Failed to write project file: %s", temp_str.c_str());
        write_ok = false;
    }
    const int flush_result = std::fflush(out);
    const int stream_error = std::ferror(out);
    if ((flush_result != 0 || stream_error != 0) && write_ok) {
        LOG_ERROR("Failed to write project file: %s", temp_str.c_str());
        write_ok = false;
    }
    if (std::fclose(out) != 0) {
        LOG_ERROR("Failed to close project file: %s", temp_str.c_str());
        write_ok = false;
    }
    if (!write_ok)
        return fail_save();

    // 2. Sidecar: create the directory, then ownership, then the journal
    //    (the torn-save marker must land before any part changes), then the
    //    parts themselves.
    if (!parts_exist) {
        fs::create_directories(parts_dir, ec);
        if (ec) {
            LOG_ERROR("Could not create parts directory %s: %s", parts_dir.string().c_str(),
                      ec.message().c_str());
            return fail_save();
        }
        created_parts_dir = true;
    }
    if (!writeContainerFile(parts_dir, kOwnershipFileName, "ownership", ownership_bytes,
                            created_ownership))
        return fail_save();
    if (!writeContainerFile(parts_dir, kJournalFileName, "journal", journal_bytes, created_journal))
        return fail_save();
    // Parts whose bytes already match on disk are skipped: a rename or a
    // switch then rewrites only the manifest, and an unchanged re-save
    // writes no part at all. Either outcome (written or byte-identical)
    // leaves the recorded digest equal to what is now on disk, so a failed
    // save later in this call cannot make the next save claim an external
    // edit for a part this one already rewrote.
    if (partNeedsWrite(parts_dir / kDocumentFileName, document_bytes)) {
        if (!writeContainerFile(parts_dir, kDocumentFileName, kDocumentPartId, document_bytes,
                                created_document))
            return fail_save();
    }
    m_recorded_shas[kDocumentPartId] = document_sha;
    // Section parts take the same content skip: an unchanged section
    // rewrites nothing, so only the file the edit touched moves on disk.
    for (const SectionPart &part : section_parts) {
        const std::string file = part.key + ".json";
        if (partNeedsWrite(parts_dir / file, part.bytes)) {
            bool created = false;
            if (!writeContainerFile(parts_dir, file, part.key, part.bytes, created))
                return fail_save();
            if (created)
                created_section_parts.push_back(part.key);
        }
        m_recorded_shas[part.key] = part.sha;
    }
    if (!graph_parts.empty()) {
        const fs::path graphs_dir = parts_dir / kGraphsDirName;
        if (!fs::is_directory(graphs_dir, ec)) {
            fs::create_directories(graphs_dir, ec);
            if (ec) {
                LOG_ERROR("Could not create graph parts directory %s: %s",
                          graphs_dir.string().c_str(), ec.message().c_str());
                return fail_save();
            }
            created_graphs_dir = true;
        }
        for (const GraphPart &part : graph_parts) {
            if (partNeedsWrite(graphs_dir / (part.id + ".json"), part.bytes)) {
                bool created_part = false;
                if (!writeContainerFile(graphs_dir, part.id + ".json",
                                        std::string(kGraphPartIdPrefix) + part.id, part.bytes,
                                        created_part))
                    return fail_save();
                if (created_part)
                    created_graph_parts.push_back(part.id);
            }
            m_recorded_shas[std::string(kGraphPartIdPrefix) + part.id] = part.sha;
        }
    }

    // 3. Publish: the manifest rename is the commit point (failRename seam).
    //    Never remove the target before rename: on failure the previous
    //    manifest is intact.
    std::error_code rename_error;
    if (ProjectSerializer::testHooks().failRename && ProjectSerializer::testHooks().failRename())
        rename_error = std::make_error_code(std::errc::io_error);
    else
        fs::rename(temp, target, rename_error);
    if (rename_error) {
        LOG_ERROR("Failed to replace project file %s: %s", path.c_str(),
                  rename_error.message().c_str());
        return fail_save();
    }
    manifest_temp_open = false;

    // 4. Committed: drop the torn-save journal. A leftover (this removal
    //    failing, or a crash in this window) fails the next load closed and
    //    the next save replaces it, so the error is logged and the save
    //    stands — the manifest and parts it published are consistent.
    ec.clear();
    const fs::path journal_path = parts_dir / kJournalFileName;
    if (fs::exists(journal_path, ec)) {
        fs::remove(journal_path, ec);
        if (ec)
            LOG_ERROR("Could not remove save journal %s: %s", journal_path.string().c_str(),
                      ec.message().c_str());
    }

    // 5. Committed: drop graph parts the manifest no longer declares — a
    //    deleted record's file, or everything when this save wrote no graph
    //    index at all. Only after the commit, so the previous manifest can
    //    never reference a file this removal took. Best-effort: a leftover
    //    is unreferenced noise the next save removes again.
    {
        std::error_code dir_error;
        const fs::path graphs_dir = parts_dir / kGraphsDirName;
        if (fs::is_directory(graphs_dir, dir_error)) {
            std::set<std::string> declared;
            for (const GraphPart &part : graph_parts)
                declared.insert(part.id + ".json");
            for (const auto &entry : fs::directory_iterator(graphs_dir, dir_error)) {
                std::error_code entry_error;
                if (!entry.is_regular_file(entry_error) || entry_error)
                    continue;
                const std::string name = entry.path().filename().string();
                if (declared.count(name) != 0)
                    continue;
                std::error_code remove_error;
                fs::remove(entry.path(), remove_error);
                if (remove_error)
                    LOG_WARN("Could not remove stale graph part %s: %s",
                             entry.path().string().c_str(), remove_error.message().c_str());
            }
        }
    }

    // 5b. Committed: drop section parts the manifest no longer declares —
    //     the section was cleared since the previous save. Same rules as
    //     the graph sweep: after the commit, best-effort, a leftover is
    //     unreferenced noise the next save removes again.
    for (const auto &spec : kSectionParts) {
        if (declared_sections.count(spec.key) != 0)
            continue;
        const fs::path stale = parts_dir / (std::string(spec.key) + ".json");
        std::error_code remove_error;
        fs::remove(stale, remove_error);
        if (remove_error)
            LOG_WARN("Could not remove stale section part %s: %s", stale.string().c_str(),
                     remove_error.message().c_str());
    }

    // 6. Save As: release the load source's parts under the strict
    //    ownership rules in releasePreviousParts(). Only a restored (loaded)
    //    path is tracked: a save-chain keeps every earlier target loadable
    //    (the recent-files contract), and releasing consumes the source —
    //    the project has moved, there is nothing further to release.
    if (m_previous_path) {
        const fs::path previous(*m_previous_path);
        // A case-variant spelling of the previous path is the same file on a
        // case-insensitive filesystem, not a Save As: lexical != alone would
        // release the sidecar this save just wrote (data loss behind a
        // successful save).
        std::error_code equivalent_error;
        const bool same_file = fs::equivalent(previous, target, equivalent_error);
        if (!same_file && previous != target) {
            releasePreviousParts(previous, project_id, parts_dir);
            m_previous_path.reset();
        }
    }

    // 6. Commit identity. A legacy file that just became a container is
    //    reported once, like the TRS-69 GUID migration notice.
    if (m_loaded_legacy)
        LOG_INFO("Upgraded project %s to the container format", path.c_str());
    m_project_id = project_id;
    m_loaded_legacy = false;
    return true;
}

std::optional<nlohmann::json> ContainerProjectStore::read(const std::string &path) {
    return readImpl(path, false);
}

std::optional<nlohmann::json> ContainerProjectStore::readForReload(const std::string &path) {
    auto root = readImpl(path, true);
    // A reload never requires a reset: the live project stands on every
    // failure, so the structural-failure flag readImpl() may have set for a
    // corrupt adopted part is cleared to keep this path's contract.
    m_last_read_requires_reset = false;
    if (!root) {
        m_adopted_edits = false; // nothing was adopted into a live document
        return root;
    }
    // An adoption is a staged digest that differs from what the last
    // committed read or write recorded for that part — the manifest's
    // claim. The caller must persist it (see reloadAdoptedParts()).
    m_adopted_edits = false;
    for (const auto &[id, sha] : m_staged_recorded_shas) {
        const auto recorded = m_recorded_shas.find(id);
        if (recorded != m_recorded_shas.end() && recorded->second != sha) {
            m_adopted_edits = true;
            break;
        }
    }
    return root;
}

std::optional<nlohmann::json> ContainerProjectStore::readImpl(const std::string &path,
                                                              bool adopt_externally_edited) {
    m_last_read_requires_reset = false;
    m_staged_project_id.reset();
    m_staged_path.reset();
    m_staged_legacy = false;
    m_staged_recorded_shas.clear();
    m_adopted_edits = false;
    m_flow_reference.reset();

    const fs::path target(path);
    const auto text = readProjectFileText(target, "project file");
    if (!text)
        return std::nullopt;
    auto root = parseProjectJsonText(*text, "project file");
    if (!root)
        return std::nullopt;

    if (!root->contains("format")) {
        // Legacy v1/v2 single file: the document root itself. The identity
        // stages without a project_id — the first save mints one
        // (upgrade-on-save) — and the migration is recorded so that save can
        // report it.
        m_staged_path = path;
        m_staged_legacy = true;
        return root;
    }

    // A malformed container fails closed with a reset: no coherent project
    // can be restored from it (the issue #113 section-shape rule), and every
    // diagnostic names the offending part. Format and version refusals keep
    // the live project instead, mirroring fromJson()'s version gate.
    const auto structural = [&]() -> std::optional<nlohmann::json> {
        m_last_read_requires_reset = true;
        return std::nullopt;
    };

    const nlohmann::json &format = (*root)["format"];
    if (!format.is_string() || format != kContainerFormat) {
        LOG_ERROR("Unknown project file format in %s: %s", path.c_str(),
                  format.is_string() ? format.get<std::string>().c_str() : "not a string");
        return std::nullopt;
    }
    if (!root->contains("version") || !(*root)["version"].is_number_integer()) {
        LOG_ERROR("Invalid container version in %s: expected an integer", path.c_str());
        return std::nullopt;
    }
    const int version = (*root)["version"].get<int>();
    if (version < kContainerOldestReadableVersion || version > kContainerVersion) {
        if (version > kContainerVersion)
            LOG_ERROR("Project file %s has version %d, which is newer than this "
                      "build's format version %d",
                      path.c_str(), version, kContainerVersion);
        else
            LOG_ERROR("Project file %s has unsupported container version %d (this build "
                      "reads versions %d through %d)",
                      path.c_str(), version, kContainerOldestReadableVersion, kContainerVersion);
        return std::nullopt;
    }

    if (!root->contains("project_id") || !(*root)["project_id"].is_string() ||
        (*root)["project_id"].get<std::string>().empty()) {
        LOG_ERROR("Container %s declares no project_id", path.c_str());
        return structural();
    }
    const std::string manifest_project_id = (*root)["project_id"].get<std::string>();

    // Test-flow references (TRS-99 follow-up 7). Manifest-level, so it is
    // validated with the other manifest fields: at most one entry, a
    // non-empty string file, and the non_portable flag exactly matching the
    // path form — an absolute path carries the flag, a relative one never
    // does (a relative entry is by construction inside the project, so a
    // parent traversal is refused too). The entry resolves to an absolute
    // path; a flow file missing on disk is not this gate's concern, the
    // panel reports that when it loads the selection.
    std::optional<FlowReference> flow_reference;
    if (root->contains("flows")) {
        const nlohmann::json &flows = (*root)["flows"];
        const auto flows_error = [&](const std::string &why) -> std::optional<nlohmann::json> {
            LOG_ERROR("Container %s: 'flows' %s", path.c_str(), why.c_str());
            return structural();
        };
        if (!flows.is_array())
            return flows_error("must be an array");
        if (flows.size() > 1)
            return flows_error("declares more than one entry; at most one is supported");
        if (!flows.empty()) {
            const nlohmann::json &entry = flows[0];
            const auto entry_error = [&](const std::string &why) -> std::optional<nlohmann::json> {
                LOG_ERROR("Container %s: flows[0] %s", path.c_str(), why.c_str());
                return structural();
            };
            if (!entry.is_object())
                return entry_error("must be an object");
            if (!entry.contains("file") || !entry["file"].is_string() ||
                entry["file"].get<std::string>().empty())
                return entry_error("needs a non-empty string 'file'");
            if (entry.contains("non_portable") && !entry["non_portable"].is_boolean())
                return entry_error("non_portable must be a boolean");
            const std::string file = entry["file"].get<std::string>();
            const fs::path file_path(file);
            const bool absolute = file_path.is_absolute();
            const bool non_portable = entry.value("non_portable", false);
            if (absolute && !non_portable)
                return entry_error("an absolute flow path must carry non_portable: true");
            if (!absolute && non_portable)
                return entry_error("a relative flow path must not carry non_portable");
            if (!absolute && containsParentTraversal(file_path))
                return entry_error(
                    "a relative flow path with parent traversal points outside the project");
            fs::path resolved = absolute ? file_path : target.parent_path() / file_path;
            std::error_code flow_error;
            resolved = fs::absolute(resolved, flow_error);
            if (flow_error)
                return entry_error("cannot be resolved to an absolute path");
            flow_reference = FlowReference{resolved.lexically_normal().string(), non_portable};
        }
    }

    const fs::path parts_dir = containerPartsDir(target);
    if (!fs::is_directory(parts_dir)) {
        LOG_ERROR("Project %s declares parts in %s, but that directory is missing", path.c_str(),
                  parts_dir.string().c_str());
        return structural();
    }
    const auto ownership = readPartsOwnership(parts_dir);
    if (!ownership) {
        LOG_ERROR("Parts directory %s has no readable ownership marker; refusing to load %s",
                  parts_dir.string().c_str(), path.c_str());
        return structural();
    }
    const std::string owner = (*ownership)["project_id"].get<std::string>();
    if (owner != manifest_project_id) {
        LOG_ERROR("Parts directory %s belongs to project %s, but the container %s declares "
                  "project %s",
                  parts_dir.string().c_str(), owner.c_str(), path.c_str(),
                  manifest_project_id.c_str());
        return structural();
    }
    if (fs::exists(parts_dir / kJournalFileName)) {
        // Name the parts the interrupted save was writing, from the journal.
        std::string in_flight = "unknown";
        if (const auto journal_text =
                readProjectFileText(parts_dir / kJournalFileName, "save journal")) {
            if (const auto journal = parseProjectJsonText(*journal_text, "save journal");
                journal && journal->is_object() && journal->contains("parts") &&
                (*journal)["parts"].is_array()) {
                in_flight.clear();
                for (const auto &entry : (*journal)["parts"]) {
                    if (entry.is_string())
                        in_flight += (in_flight.empty() ? "" : ", ") + entry.get<std::string>();
                }
                if (in_flight.empty())
                    in_flight = "unknown";
            }
        }
        LOG_ERROR("Torn save detected in %s: the save journal %s is present (a save was "
                  "interrupted); parts in flight: %s",
                  path.c_str(), (parts_dir / kJournalFileName).string().c_str(), in_flight.c_str());
        return structural();
    }
    if (!root->contains("document") || !(*root)["document"].is_object()) {
        LOG_ERROR("Container %s declares no 'document' part", path.c_str());
        return structural();
    }
    const nlohmann::json &document = (*root)["document"];
    if (!document.contains("file") || !document["file"].is_string() ||
        !document.contains("sha256") || !document["sha256"].is_string()) {
        LOG_ERROR("Container %s has a malformed 'document' entry (string file and sha256 "
                  "required)",
                  path.c_str());
        return structural();
    }
    const std::string relative = document["file"].get<std::string>();
    const fs::path relative_path(relative);
    const std::string parts_prefix = target.filename().string() + kPartsSuffix + "/";
    if (relative_path.is_absolute() || containsParentTraversal(relative_path) ||
        relative.compare(0, parts_prefix.size(), parts_prefix) != 0) {
        LOG_ERROR("Part 'document' of %s points outside the parts directory: %s", path.c_str(),
                  relative.c_str());
        return structural();
    }
    const fs::path part_path = target.parent_path() / relative_path;
    const auto part_text = readProjectFileText(part_path, "part 'document'");
    if (!part_text)
        return structural(); // the open/cap failure above already names the part
    const std::string digest = simulator::sha256::hex(*part_text);
    if (digest != document["sha256"].get<std::string>()) {
        if (!adopt_externally_edited) {
            LOG_ERROR("sha256 mismatch for part 'document' of %s: manifest declares %s, file is %s "
                      "(interrupted or externally edited)",
                      path.c_str(), document["sha256"].get<std::string>().c_str(), digest.c_str());
            return structural();
        }
        LOG_INFO("Adopting externally edited part 'document' of %s: manifest sha256 %s, file is %s",
                 path.c_str(), document["sha256"].get<std::string>().c_str(), digest.c_str());
    }
    m_staged_recorded_shas[kDocumentPartId] = digest;
    auto part_root = parseProjectJsonText(*part_text, "part 'document'");
    if (!part_root)
        return structural(); // the parse failure above already names the part
    if (!part_root->is_object()) {
        LOG_ERROR("Part 'document' of %s is not a JSON object", path.c_str());
        return structural();
    }

    // App-level section parts (TRS-99 follow-up 6). A declared section
    // travels in its own envelope part and wins over a copy left in the
    // document (only a hand-edited manifest can produce both); an
    // undeclared section stays in the document part, which is how a
    // pre-follow-up-6 container reads. Every failure names the part.
    for (const auto &spec : kSectionParts) {
        if (!root->contains(spec.key))
            continue;
        const nlohmann::json &entry = (*root)[spec.key];
        if (!entry.is_object() || !entry.contains("file") || !entry["file"].is_string() ||
            !entry.contains("sha256") || !entry["sha256"].is_string()) {
            LOG_ERROR("Container %s has a malformed '%s' entry (string file and sha256 required)",
                      path.c_str(), spec.key);
            return structural();
        }
        // Exact match against the fixed path the writer produces: this pins
        // the file name and proves containment in one comparison (no user
        // input can make the expected string deviate).
        const std::string relative = entry["file"].get<std::string>();
        const std::string expected_relative = parts_prefix + spec.key + ".json";
        if (relative != expected_relative) {
            LOG_ERROR("Part '%s' of %s declares file '%s', expected '%s'", spec.key, path.c_str(),
                      relative.c_str(), expected_relative.c_str());
            return structural();
        }
        const std::string label = std::string("part '") + spec.key + "'";
        std::string actual_sha;
        auto envelope = readDeclaredPartObject(target.parent_path() / relative, label, path,
                                               entry["sha256"].get<std::string>(),
                                               adopt_externally_edited, &actual_sha);
        if (!envelope)
            return structural(); // the diagnostic above already names the part
        m_staged_recorded_shas[spec.key] = actual_sha;
        const auto header_error = [&](const std::string &why) -> std::optional<nlohmann::json> {
            LOG_ERROR("%s of %s %s", label.c_str(), path.c_str(), why.c_str());
            return structural();
        };
        if (!envelope->contains("format") || !(*envelope)["format"].is_string() ||
            (*envelope)["format"] != spec.format)
            return header_error(std::string("does not declare the ") + spec.format + " format");
        if (!envelope->contains("version") || !(*envelope)["version"].is_number_integer() ||
            (*envelope)["version"].get<int>() != kSectionPartVersion)
            return header_error("has an unsupported part version");
        if (!envelope->contains("id") || !(*envelope)["id"].is_string() ||
            (*envelope)["id"].get<std::string>() != spec.key)
            return header_error("declares a different section id");
        if (!envelope->contains("payload") || !(*envelope)["payload"].is_object())
            return header_error("has no object 'payload'");
        (*part_root)[spec.key] = (*envelope)["payload"];
    }

    // Graph index (TRS-99 follow-up 5). A manifest without `graphs` is a
    // pre-split container — or an empty collection's save — where the
    // document root is the whole payload and travels as-is; the next save
    // upgrades it in place. Only a document that actually carries the
    // payload proves that layout: a split document whose index was lost
    // must fail closed instead of loading as an empty project.
    if (!root->contains("graphs")) {
        if (!part_root->contains("graphs") && !part_root->contains("graph_id") &&
            !part_root->contains("components")) {
            LOG_ERROR("Container %s has no graph index, and its document carries no graph "
                      "payload (not a pre-split container)",
                      path.c_str());
            return structural();
        }
        LOG_INFO("Container %s has no graph index; loading its document as-is", path.c_str());
        m_staged_project_id = manifest_project_id;
        m_staged_path = path;
        m_flow_reference = flow_reference;
        return part_root;
    }

    // A declared graph index must be well formed: every entry names one
    // part file under graphs/ (containment-checked, digest-checked below),
    // ids are unique and file-name safe, and active_graph names one of them.
    const nlohmann::json &graphs = (*root)["graphs"];
    if (!graphs.is_array() || graphs.empty()) {
        LOG_ERROR("Container %s: 'graphs' must be a non-empty array", path.c_str());
        return structural();
    }
    struct LoadedGraph {
        std::string id;
        std::string name;
        nlohmann::json state;
    };
    std::vector<LoadedGraph> loaded;
    std::set<std::string> seen_ids;
    const std::string graphs_prefix = parts_prefix + kGraphsDirName + "/";
    for (size_t i = 0; i < graphs.size(); ++i) {
        const std::string entry_label = "graphs[" + std::to_string(i) + "]";
        const auto entry_error = [&](const std::string &why) -> std::optional<nlohmann::json> {
            LOG_ERROR("Container %s: %s %s", path.c_str(), entry_label.c_str(), why.c_str());
            return structural();
        };
        const nlohmann::json &entry = graphs[i];
        if (!entry.is_object())
            return entry_error("must be an object");
        if (!entry.contains("id") || !entry["id"].is_string())
            return entry_error("needs a string 'id'");
        if (!entry.contains("name") || !entry["name"].is_string())
            return entry_error("needs a string 'name'");
        if (!entry.contains("file") || !entry["file"].is_string())
            return entry_error("needs a string 'file'");
        if (!entry.contains("sha256") || !entry["sha256"].is_string())
            return entry_error("needs a string 'sha256'");
        const std::string id = entry["id"].get<std::string>();
        if (!validGraphId(id))
            return entry_error("has a malformed graph id '" + id + "'");
        if (!seen_ids.insert(id).second)
            return entry_error("duplicates graph id '" + id + "'");
        const std::string graph_relative = entry["file"].get<std::string>();
        const fs::path graph_relative_path(graph_relative);
        if (graph_relative_path.is_absolute() || containsParentTraversal(graph_relative_path) ||
            graph_relative.compare(0, graphs_prefix.size(), graphs_prefix) != 0) {
            LOG_ERROR("Part '%s%s' of %s points outside the parts directory: %s",
                      kGraphPartIdPrefix, id.c_str(), path.c_str(), graph_relative.c_str());
            return structural();
        }
        loaded.push_back({id, entry["name"].get<std::string>(), nlohmann::json::object()});
    }

    // active_graph names the active record's id, never an index.
    if (!root->contains("active_graph") || !(*root)["active_graph"].is_string()) {
        LOG_ERROR("Container %s: 'active_graph' must name the active graph id", path.c_str());
        return structural();
    }
    const std::string active_id = (*root)["active_graph"].get<std::string>();
    size_t active_index = 0;
    bool active_found = false;
    for (size_t i = 0; i < loaded.size(); ++i) {
        if (loaded[i].id == active_id) {
            active_index = i;
            active_found = true;
            break;
        }
    }
    if (!active_found) {
        LOG_ERROR("Container %s: 'active_graph' names unknown graph id '%s'", path.c_str(),
                  active_id.c_str());
        return structural();
    }

    // Read every declared part: cap, digest, parse, header, payload.
    for (size_t i = 0; i < graphs.size(); ++i) {
        const std::string id = loaded[i].id;
        const std::string part_label = std::string("part '") + kGraphPartIdPrefix + id + "'";
        const fs::path graph_path = target.parent_path() / graphs[i]["file"].get<std::string>();
        std::string actual_sha;
        auto graph_root = readDeclaredPartObject(graph_path, part_label, path,
                                                 graphs[i]["sha256"].get<std::string>(),
                                                 adopt_externally_edited, &actual_sha);
        if (!graph_root)
            return structural(); // the diagnostic above already names the part
        m_staged_recorded_shas[std::string(kGraphPartIdPrefix) + id] = actual_sha;
        if (!graph_root->contains("format") || !(*graph_root)["format"].is_string() ||
            (*graph_root)["format"] != kGraphPartFormat) {
            LOG_ERROR("%s of %s does not declare the %s format", part_label.c_str(), path.c_str(),
                      kGraphPartFormat);
            return structural();
        }
        if (!graph_root->contains("version") || !(*graph_root)["version"].is_number_integer() ||
            (*graph_root)["version"].get<int>() != kGraphPartVersion) {
            LOG_ERROR("%s of %s has an unsupported part version", part_label.c_str(), path.c_str());
            return structural();
        }
        if (!graph_root->contains("id") || !(*graph_root)["id"].is_string() ||
            (*graph_root)["id"].get<std::string>() != id) {
            LOG_ERROR("%s of %s declares a different graph id", part_label.c_str(), path.c_str());
            return structural();
        }
        graph_root->erase("format");
        graph_root->erase("version");
        graph_root->erase("id");
        loaded[i].state = std::move(*graph_root);
    }

    // Reassemble the exact document shape the save split from: a version-1
    // document was a single implicit "Main" record with its payload at the
    // top level; anything else was the v2 graphs array with an index-based
    // active_graph. fromJson() then sees the same root a legacy file has.
    nlohmann::json reassembled = *part_root;
    const bool v1_document = reassembled.contains("version") &&
                             reassembled["version"].is_number_integer() &&
                             reassembled["version"].get<int>() == 1;
    if (v1_document) {
        if (loaded.size() != 1) {
            LOG_ERROR("Container %s: a version-1 document must declare exactly one graph, but "
                      "declares %zu",
                      path.c_str(), loaded.size());
            return structural();
        }
        for (const auto &[key, value] : loaded[0].state.items())
            reassembled[key] = value;
        reassembled["graph_id"] = loaded[0].id;
    } else {
        nlohmann::json graphs_out = nlohmann::json::array();
        for (const LoadedGraph &graph : loaded)
            graphs_out.push_back({{"id", graph.id}, {"name", graph.name}, {"state", graph.state}});
        reassembled["graphs"] = std::move(graphs_out);
        reassembled["active_graph"] = active_index;
    }

    m_staged_project_id = manifest_project_id;
    m_staged_path = path;
    m_flow_reference = flow_reference;
    return reassembled;
}

void ContainerProjectStore::finishLoad(StoreLoadOutcome outcome) {
    switch (outcome) {
    case StoreLoadOutcome::Restored:
        m_project_id = m_staged_project_id;
        m_previous_path = m_staged_path;
        m_loaded_legacy = m_staged_legacy;
        m_recorded_shas = std::move(m_staged_recorded_shas);
        break;
    case StoreLoadOutcome::Reset:
        forgetIdentity();
        break;
    case StoreLoadOutcome::Rejected:
        break; // the live project stands: keep its identity, drop the staged one
    }
    if (outcome != StoreLoadOutcome::Restored)
        m_adopted_edits = false; // only a committed adoption matters
    m_staged_project_id.reset();
    m_staged_path.reset();
    m_staged_legacy = false;
    m_staged_recorded_shas.clear();
}

void ContainerProjectStore::forgetIdentity() {
    m_project_id.reset();
    m_previous_path.reset();
    m_loaded_legacy = false;
    // New is a different project: its parts are not the ones the recorded
    // digests describe, so a later save must not claim an external edit
    // against another project's files.
    m_recorded_shas.clear();
    m_staged_project_id.reset();
    m_staged_path.reset();
    m_staged_legacy = false;
    m_staged_recorded_shas.clear();
}
