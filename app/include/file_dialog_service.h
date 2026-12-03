// app/include/file_dialog_service.h
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Runs native file dialogs off the GUI thread.
//
// A synchronous pfd::open_file(...).result() blocks the GUI thread for as long
// as the dialog is open, which stalls AgentServer::pump(): the park clock
// never advances and a queued agent call hangs until the 120 s bridge deadline
// instead of receiving BUSY after the 30 s park timeout. FileDialogService
// runs dialogs through a backend on its own worker and delivers each result
// through pump() on the caller's thread, so the GUI thread never blocks and
// AppAgentHost::appModalOpen() (through setFileDialogService) can report the
// open dialog, parking the agent queue for the whole dialog lifetime.
//
// Exactly one dialog runs at a time: a request while one is open is refused
// with a false return. Each completion runs exactly once, on the thread that
// calls pump() (the GUI thread in the app), never on the worker. busy() stays
// true from the request until the result has been delivered, so the modal
// state never flickers between the worker finishing and the pump.
//
// A backend op is blocking: it returns the chosen paths when the dialog
// closes (empty for a cancel). FileDialogService owns the worker, the busy
// state, and the delivery, so a backend never spawns threads or calls back.
class FileDialogBackend {
  public:
    virtual ~FileDialogBackend() = default;

    virtual std::vector<std::string> openFile(const std::string &title,
                                              const std::vector<std::string> &filters) = 0;
    virtual std::vector<std::string> saveFile(const std::string &title,
                                              const std::vector<std::string> &filters,
                                              const std::string &default_name) = 0;

    // Blocking folder picker: returns the chosen directory path, or an empty
    // vector when the user cancelled. Same worker/busy contract as the other
    // ops.
    virtual std::vector<std::string> selectFolder(const std::string &title,
                                                  const std::string &default_path) = 0;
};

class FileDialogService {
  public:
    using OpenResult = std::function<void(const std::vector<std::string> &)>;

    // Takes ownership of the backend; the worker runs its blocking ops.
    explicit FileDialogService(std::unique_ptr<FileDialogBackend> backend);
    ~FileDialogService();

    FileDialogService(const FileDialogService &) = delete;
    FileDialogService &operator=(const FileDialogService &) = delete;

    // Starts an async open-file dialog. Returns false when another dialog is
    // still open; the completion is then not called. Completion runs on a
    // later pump() after the dialog closes: paths is empty when the user
    // cancelled, otherwise the chosen paths.
    bool requestOpenFile(std::string title, std::vector<std::string> filters, OpenResult done);

    // Starts an async save-file dialog. Same contract as requestOpenFile().
    bool requestSaveFile(std::string title, std::vector<std::string> filters,
                         std::string default_name, OpenResult done);

    // Starts an async folder picker. Same contract as requestOpenFile(): the
    // completion receives the chosen directory, or an empty vector when the
    // user cancelled.
    bool requestSelectFolder(std::string title, std::string default_path, OpenResult done);

    // Delivers the finished dialog's result. Call once per frame from the GUI
    // thread.
    void pump();

    // True from the request until the result has been delivered.
    bool busy() const;

  private:
    struct Impl;
    Impl *m_impl;
};
