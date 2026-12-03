#pragma once

#include <functional>
#include <string>

class UiFontController;
class FileDialogService;

// The Settings window (View > Preferences > UI Font...): the monospaced font picker and the
// Team library root picker. Picking a font family applies it at once through
// UiFontController; the window only presents the controller's state. The Team root is held
// here and pushed out through onTeamRootChanged when it changes; the app owns persistence
// ([Library] TeamRoot in the SettingsStore) and the library re-scan.
class SettingsPanelWidget {
  public:
    void draw(bool *p_open, UiFontController &fonts);

    void setTeamRoot(std::string path) { m_team_root = std::move(path); }
    void setFileDialogService(FileDialogService *service) { m_file_dialog = service; }
    // Called with the new root ("" when cleared) after Browse or Clear.
    void setOnTeamRootChanged(std::function<void(const std::string &)> callback) {
        m_on_team_root_changed = std::move(callback);
    }

  private:
    std::string m_team_root;
    FileDialogService *m_file_dialog = nullptr;
    std::function<void(const std::string &)> m_on_team_root_changed;
};
