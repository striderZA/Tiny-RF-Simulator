#define IMGUI_DEFINE_MATH_OPERATORS
#include "app.h"
#include "file_dialog_service.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl2.h"
#include "imgui_test_engine/imgui_te_engine.h"
#include "imgui_test_engine/imgui_te_exporters.h"
#include "imgui_test_engine/imgui_te_ui.h"
#include <GLFW/glfw3.h>
#include <cstdlib>
#include <functional>
#include <imnodes.h>
#include <implot.h>
#include <mutex>
#include <utility>

extern void RegisterUiTests(ImGuiTestEngine *engine, RfSimulatorApp &app,
                            std::function<void(std::string)> choosePath);

namespace {
class UiDialogBackend final : public FileDialogBackend {
  public:
    void choosePath(std::string path) {
        std::lock_guard lock(m_mutex);
        m_next_path = std::move(path);
    }
    std::vector<std::string> openFile(const std::string &,
                                      const std::vector<std::string> &) override {
        return takePath();
    }
    std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                      const std::string &) override {
        return {};
    }
    std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
        return takePath();
    }

  private:
    std::vector<std::string> takePath() {
        std::lock_guard lock(m_mutex);
        return m_next_path.empty() ? std::vector<std::string>{}
                                   : std::vector<std::string>{std::exchange(m_next_path, {})};
    }
    std::mutex m_mutex;
    std::string m_next_path;
};
} // namespace

int main() {
    if (!glfwInit())
        return 1;

    // UI cases resize the Node Editor to 900x700; keep the test viewport large enough for docking,
    // and tall enough that the auto-fitting Settings window (about 940 px at the largest UI font)
    // is not clipped by the client height.
    GLFWwindow *window = glfwCreateWindow(1280, 1024, "RF Simulator UI Tests", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImNodes::CreateContext();

    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL2_Init();

    // The picker case changes the UI font, and the test engine restores ImGuiIO after every case,
    // FontDefault included. A run that starts on a saved non-default font would then restore a
    // pointer that the case had already freed. Start on Default, and put the developer's saved
    // choice back before exit.
    SessionState ui_font_state;
    std::vector<std::pair<std::string, std::string>> saved_ui_font;
    for (const char *key : UiFontController::persistedKeys()) {
        saved_ui_font.emplace_back(key, ui_font_state.load(UiFontController::kSection, key, ""));
        ui_font_state.save(UiFontController::kSection, key, "");
    }

    auto backend = std::make_unique<UiDialogBackend>();
    auto &dialog = *backend;
    RfSimulatorApp app(std::make_unique<FileDialogService>(std::move(backend)));

    ImGuiTestEngine *engine = ImGuiTestEngine_CreateContext();
    ImGuiTestEngineIO &test_io = ImGuiTestEngine_GetIO(engine);
    test_io.ConfigVerboseLevel = ImGuiTestVerboseLevel_Info;
    test_io.ConfigVerboseLevelOnError = ImGuiTestVerboseLevel_Debug;
    test_io.ConfigRunSpeed = ImGuiTestRunSpeed_Fast;
    test_io.ConfigLogToTTY = true;
    // The full scripted UI suite performs many real input actions; allow
    // slower debug/headless runs more than the engine's 60-second default.
    test_io.ConfigWatchdogWarning = 60.0f;
    test_io.ConfigWatchdogKillTest = 120.0f;
    test_io.ConfigSavedSettings = false;

    ImGuiTestEngine_Start(engine, ImGui::GetCurrentContext());
    ImGuiTestEngine_InstallDefaultCrashHandler();

    RegisterUiTests(engine, app,
                    [&dialog](std::string path) { dialog.choosePath(std::move(path)); });
    // The CTest gate runs the whole suite; a developer (or an agent mid-change)
    // can narrow a local run with RF_SIM_UI_FILTER=<test-name substring>
    // without touching the queue default.
    const char *filter = std::getenv("RF_SIM_UI_FILTER");
    ImGuiTestEngine_QueueTests(engine, ImGuiTestGroup_Tests, filter != nullptr ? filter : "all");

    int done_frames = 0;
    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        if (test_io.IsRequestingMaxAppSpeed)
            glfwSwapInterval(0);
        // Between frames, as in the application loop: a queued UI font is installed here.
        app.applyPendingUiFont();

        ImGui_ImplOpenGL2_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        ImGui::DockSpaceOverViewport(ImGui::GetID("MainDockSpace"), nullptr,
                                     ImGuiDockNodeFlags_PassthruCentralNode);

        app.draw_ui();
        app.update_dsp();
        ImGuiTestEngine_ShowTestEngineWindows(engine, nullptr);

        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.45f, 0.55f, 0.60f, 1.00f);
        glClear(GL_COLOR_BUFFER_BIT);

        ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData());

        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            glfwMakeContextCurrent(window);
        }

        glfwSwapBuffers(window);

        ImGuiTestEngine_PostSwap(engine);

        if (ImGuiTestEngine_IsTestQueueEmpty(engine))
            done_frames++;
        else
            done_frames = 0;

        if (done_frames > 10)
            break;
    }

    ImGuiTestEngine_Stop(engine);

    int count_tested = 0, count_success = 0;
    ImGuiTestEngine_GetResult(engine, count_tested, count_success);
    ImGuiTestEngine_PrintResultSummary(engine);

    // A filter that matched nothing must not read as a green run: the queue
    // would report 0/0 passed and the typo would go unnoticed.
    int exit_code;
    if (filter != nullptr && count_tested == 0) {
        std::fprintf(stderr, "RF_SIM_UI_FILTER \"%s\" matched no tests.\n", filter);
        exit_code = 2;
    } else {
        exit_code = (count_tested > 0 && count_tested == count_success) ? 0 : 1;
    }

    ImGui_ImplOpenGL2_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    ImPlot::DestroyContext();
    ImNodes::DestroyContext();

    ImGuiTestEngine_DestroyContext(engine);

    glfwDestroyWindow(window);
    glfwTerminate();

    for (const auto &[key, value] : saved_ui_font)
        ui_font_state.save(UiFontController::kSection, key.c_str(), value.c_str());
    return exit_code;
}
