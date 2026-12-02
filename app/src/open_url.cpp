#include "open_url.h"

#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
extern char **environ;
#endif

bool openUrlInBrowser(const std::string &url) {
#ifdef _WIN32
    // Release URLs are ASCII (isReleasePageUrl), so a byte-wise widen is exact.
    const std::wstring wide(url.begin(), url.end());
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return result > 32;
#else
#ifdef __APPLE__
    const char *opener = "open";
#else
    const char *opener = "xdg-open";
#endif
    char *const argv[] = {const_cast<char *>(opener), const_cast<char *>(url.c_str()), nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, opener, nullptr, nullptr, argv, environ) != 0)
        return false;
    // The opener exits once it has handed the URL to the browser. Reap it off the UI thread.
    std::thread([pid] {
        int status = 0;
        while (waitpid(pid, &status, 0) == -1 && errno == EINTR) {
        }
    }).detach();
    return true;
#endif
}
