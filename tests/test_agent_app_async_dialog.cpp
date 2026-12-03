// UI-free tests for FileDialogService: native file dialogs run asynchronously
// so the GUI thread never blocks on one, AppAgentHost reports the open dialog
// through appModalOpen() (so the agent pump parks and BUSY can fire), and each
// caller receives its result exactly once on the thread that drives pump().

#include "app_agent_host.h"
#include "file_dialog_service.h"
#include "imgui.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

bool waitFor(const std::function<bool()> &predicate, std::chrono::milliseconds timeout = 2s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate())
            return true;
        std::this_thread::sleep_for(1ms);
    }
    return predicate();
}

struct Completion {
    bool called = false;
    std::vector<std::string> paths;
    bool on_caller_thread = false;
};

// A fake backend that stands in for a native dialog: its blocking op waits on
// `release` (as a real dialog blocks until the user answers) and then returns
// the chosen paths. It runs on the service's worker, so the fake holds no
// threads itself.
class FakeBackend : public FileDialogBackend {
  public:
    // Set once the op has started (the dialog "opened"), before it waits.
    std::atomic<bool> started{false};

    std::vector<std::string> openFile(const std::string &,
                                      const std::vector<std::string> &) override {
        started.store(true);
        waitReleased();
        return m_chosen;
    }

    std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                      const std::string &) override {
        started.store(true);
        waitReleased();
        return m_chosen;
    }

    std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
        started.store(true);
        waitReleased();
        return m_chosen;
    }

    // The test arms this before the request; the service worker waits on it.
    void setRelease(std::atomic<bool> &release) { m_release = &release; }
    void respond(std::vector<std::string> chosen) { m_chosen = std::move(chosen); }

  private:
    void waitReleased() {
        while (!m_release->load())
            std::this_thread::sleep_for(1ms);
    }

    std::atomic<bool> *m_release = nullptr;
    std::vector<std::string> m_chosen{"picked.rfsim"};
};

} // namespace

TEST_CASE("A file dialog runs asynchronously and its result is delivered on the pump thread",
          "[file_dialog][agent_server]") {
    std::atomic<bool> release{false};
    auto backend = std::make_unique<FakeBackend>();
    FakeBackend *raw = backend.get();
    raw->setRelease(release);
    FileDialogService service(std::move(backend));

    Completion completion;
    std::thread::id caller_thread = std::this_thread::get_id();

    CHECK(service.requestOpenFile("Open Project", {"*.rfsim"}, [&](std::vector<std::string> paths) {
        completion.called = true;
        completion.paths = paths;
        completion.on_caller_thread = std::this_thread::get_id() == caller_thread;
    }));
    service.pump();
    REQUIRE(waitFor([&] { return service.busy() && raw->started.load(); }));

    // While the dialog is open the pump delivers nothing: the agent queue
    // would park here and receive BUSY after the park timeout.
    CHECK_FALSE(completion.called);
    service.pump();
    service.pump();
    CHECK_FALSE(completion.called);

    // The user picks a file; the dialog closes and the result is delivered on
    // the next pump, exactly once.
    release.store(true);
    REQUIRE(waitFor([&] {
        service.pump();
        return completion.called;
    }));
    REQUIRE(completion.paths.size() == 1);
    CHECK(completion.paths[0] == "picked.rfsim");
    CHECK(completion.on_caller_thread);
    CHECK_FALSE(service.busy());

    const bool was_called = completion.called;
    service.pump();
    CHECK(completion.called == was_called);
}

TEST_CASE("A cancelled file dialog reports no path and clears the busy state",
          "[file_dialog][agent_server]") {
    std::atomic<bool> release{false};
    auto backend = std::make_unique<FakeBackend>();
    FakeBackend *raw = backend.get();
    raw->setRelease(release);
    raw->respond({});
    FileDialogService service(std::move(backend));

    Completion completion;
    std::thread::id caller_thread = std::this_thread::get_id();

    CHECK(service.requestOpenFile("Open Project", {"*.rfsim"}, [&](std::vector<std::string> paths) {
        completion.called = true;
        completion.paths = paths;
        completion.on_caller_thread = std::this_thread::get_id() == caller_thread;
    }));
    service.pump();
    REQUIRE(waitFor([&] { return service.busy() && raw->started.load(); }));

    release.store(true);
    REQUIRE(waitFor([&] {
        service.pump();
        return completion.called;
    }));
    CHECK(completion.paths.empty());
    CHECK_FALSE(service.busy());
}

TEST_CASE("A request while a dialog is open is refused", "[file_dialog][agent_server]") {
    std::atomic<bool> release{false};
    auto backend = std::make_unique<FakeBackend>();
    FakeBackend *raw = backend.get();
    raw->setRelease(release);
    FileDialogService service(std::move(backend));

    Completion completion;
    CHECK(service.requestOpenFile("Open Project", {"*.rfsim"},
                                  [&](std::vector<std::string>) { completion.called = true; }));
    service.pump();
    REQUIRE(waitFor([&] { return service.busy() && raw->started.load(); }));

    Completion refused;
    CHECK_FALSE(service.requestSaveFile("Save As", {"*.rfsim"}, "out.rfsim",
                                        [&](std::vector<std::string>) { refused.called = true; }));

    release.store(true);
    REQUIRE(waitFor([&] {
        service.pump();
        return completion.called;
    }));
    CHECK_FALSE(refused.called);

    // The slot is free again.
    Completion again;
    CHECK(service.requestOpenFile("Open Project", {"*.rfsim"},
                                  [&](std::vector<std::string>) { again.called = true; }));
    service.pump();
    REQUIRE(waitFor([&] { return service.busy() && raw->started.load(); }));
    release.store(true);
    REQUIRE(waitFor([&] {
        service.pump();
        return again.called;
    }));
}
