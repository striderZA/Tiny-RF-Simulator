// app/src/file_dialog_backend_pfd.cpp
#include "file_dialog_service.h"

#include "portable-file-dialogs.h"

#include <memory>

namespace {
// Portable-file-dialogs backend. Each op runs on the FileDialogService worker
// and blocks on the pfd dialog's .result(), which waits until the user closes
// the native dialog; pfd dialogs are themselves internally asynchronous (the
// constructor returns immediately and the OS dialog lives on its own
// process/thread), so the blocking op never busy-waits the GUI thread. COM is
// pfd's own concern: its internal thread CoInitializeEx's (multithreaded, see
// pfd issue #51), so this backend needs no COM handling of its own.
class PfdFileDialogBackend final : public FileDialogBackend {
  public:
    std::vector<std::string> openFile(const std::string &title,
                                      const std::vector<std::string> &filters) override {
        auto dialog = std::make_shared<pfd::open_file>(title, ".", filters);
        return dialog->result();
    }

    std::vector<std::string> saveFile(const std::string &title,
                                      const std::vector<std::string> &filters,
                                      const std::string &default_name) override {
        auto dialog = std::make_shared<pfd::save_file>(title, default_name, filters);
        auto path = dialog->result();
        if (path.empty())
            return {};
        return {path};
    }

    std::vector<std::string> selectFolder(const std::string &title,
                                          const std::string &default_path) override {
        auto dialog = std::make_shared<pfd::select_folder>(title, default_path);
        auto path = dialog->result();
        if (path.empty())
            return {};
        return {path};
    }
};
} // namespace

std::unique_ptr<FileDialogService> makeAppFileDialogService() {
    return std::make_unique<FileDialogService>(std::make_unique<PfdFileDialogBackend>());
}
