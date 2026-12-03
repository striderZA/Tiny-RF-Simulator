// app/src/file_dialog_service.cpp
#include "file_dialog_service.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

// One persistent worker drains a queue of dialog requests. Each backend op is
// blocking (a native dialog blocks there until the user answers) and returns
// the chosen paths, which the worker hands back for the pump to deliver on
// the caller's thread. Joining in the destructor waits for the open dialog,
// so the service can shut down with one pending; the completion always runs
// on the pump thread, never on the worker.
struct FileDialogService::Impl {
    struct Request {
        std::string title;
        std::vector<std::string> filters;
        std::string default_name;
        bool save = false;
        bool folder = false;
    };

    // Start the worker only after every member the thread reads is constructed.
    // Starting it in the mem-initializer list races run() against m_mutex, m_cv,
    // and the atomics, which are still uninitialized at that point.
    explicit Impl(std::unique_ptr<FileDialogBackend> backend) : m_backend(std::move(backend)) {
        m_worker = std::thread([this] { run(); });
    }

    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_shutdown = true;
        }
        m_cv.notify_all();
        m_worker.join();
    }

    bool start(Request request) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (busy())
            return false;
        m_pending.store(true);
        m_queue.push_back(std::move(request));
        m_cv.notify_all();
        return true;
    }

    // Called with m_mutex held by start() and plain by other callers: both
    // states it reads are atomic, so this is safe without the lock.
    bool busy() const { return m_pending.load() || m_result_ready.load(); }

    void run() {
        for (;;) {
            Request request;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [&] { return m_shutdown || !m_queue.empty(); });
                if (m_shutdown && m_queue.empty())
                    return;
                request = std::move(m_queue.front());
                m_queue.pop_front();
            }
            const std::vector<std::string> paths =
                request.folder ? m_backend->selectFolder(request.title, request.default_name)
                : request.save
                    ? m_backend->saveFile(request.title, request.filters, request.default_name)
                    : m_backend->openFile(request.title, request.filters);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_result = paths;
            m_result_ready.store(true);
            m_pending.store(false);
            m_cv.notify_all();
        }
    }

    std::unique_ptr<FileDialogBackend> m_backend;
    std::thread m_worker;

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Request> m_queue;
    std::vector<std::string> m_result;
    std::atomic<bool> m_result_ready{false};
    std::atomic<bool> m_pending{false};
    bool m_shutdown = false;

    OpenResult m_done;
};

FileDialogService::FileDialogService(std::unique_ptr<FileDialogBackend> backend)
    : m_impl(new Impl(std::move(backend))) {}

FileDialogService::~FileDialogService() { delete m_impl; }

bool FileDialogService::requestOpenFile(std::string title, std::vector<std::string> filters,
                                        OpenResult done) {
    Impl::Request request;
    request.title = std::move(title);
    request.filters = std::move(filters);
    if (!m_impl->start(std::move(request)))
        return false;
    m_impl->m_done = std::move(done);
    return true;
}

bool FileDialogService::requestSaveFile(std::string title, std::vector<std::string> filters,
                                        std::string default_name, OpenResult done) {
    Impl::Request request;
    request.title = std::move(title);
    request.filters = std::move(filters);
    request.default_name = std::move(default_name);
    request.save = true;
    if (!m_impl->start(std::move(request)))
        return false;
    m_impl->m_done = std::move(done);
    return true;
}

bool FileDialogService::requestSelectFolder(std::string title, std::string default_path,
                                            OpenResult done) {
    Impl::Request request;
    request.title = std::move(title);
    request.default_name = std::move(default_path);
    request.folder = true;
    if (!m_impl->start(std::move(request)))
        return false;
    m_impl->m_done = std::move(done);
    return true;
}

void FileDialogService::pump() {
    if (!m_impl->m_result_ready.load())
        return;
    std::vector<std::string> paths;
    OpenResult done;
    {
        std::lock_guard<std::mutex> lock(m_impl->m_mutex);
        paths = std::move(m_impl->m_result);
        m_impl->m_result.clear();
        m_impl->m_result_ready.store(false);
        done = std::move(m_impl->m_done);
        m_impl->m_done = nullptr;
    }
    if (done)
        done(paths);
}

bool FileDialogService::busy() const { return m_impl->busy(); }
