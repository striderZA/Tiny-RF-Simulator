# Settings

The **View** menu holds the simulator's preferences — the interface font, its style and size, and the Team library root — under **Preferences**, and the saved-window-layout actions under **Layout**. There is no separate Settings menu.

## Team library root

The Settings window's **Team library root** section picks the directory scanned for shared team component libraries, between the Global and Project roots. **Browse...** chooses it, **Clear** turns the feature off; the value is saved in the cross-platform `settings.ini` (`[Library] TeamRoot`). See [component-library.md](component-library.md#team-library-root) for what the scan covers.


## Manage saved layouts

**View > Layout** holds the saved window-layout actions:

- **View > Layout > Load** lists the saved layouts; pick a name to restore that arrangement. With no saved layouts, the **Load** item does not appear.
- **View > Layout > Reset Layout** returns the main window's panels to the arrangement the simulator ships with. The Utility Space window keeps its own position and layout.
- **View > Layout > Save As...** saves the current arrangement — the main window and the Utility Space — under a name.
- **View > Layout > Manage...** opens the Manage Layouts window, where saved layouts can be loaded, renamed, or deleted.

## Check for updates

Choose **Help > Check for Updates...** to ask GitHub for the newest released version. The simulator compares the latest release tag with the version shown at the right end of the menu bar.

The window reports one of these results:

- **You have the newest version (X.Y.Z).**
- **vX.Y.Z is available.** — the window also shows the release page, with a **Copy release page** button, so you can read the release notes or download the archive yourself.
- **Update check failed: ...** — the reason names the problem, such as no network connection, a failed request, or neither `curl` nor `wget` being installed. Nothing is changed and the project is not touched.

**The simulator checks once when it starts**, unless you turn that off (see below). The check runs in the background, so startup and the interface keep working while it waits. There is no background timer and no first-run prompt; apart from the startup check, a check happens only when you click **Check for Updates...**.

**When a newer release is available**, the title bar at the top right shows **Update available: vX.Y.Z**. Click it to open the release page in your browser. In a narrow window the notice shortens to **Update vX.Y.Z** or **Update**, or is hidden, so the build stamp and the FPS counter stay visible. The notice stays until a check finds that you have the newest version. A startup check that fails, such as one with no network connection, shows nothing: no window and no error.

**Turn off the startup check:** choose **View > Preferences > Check for Updates at Startup** to clear it. The choice takes effect at the next start. It is saved in `app.ini` on Windows, like the other settings. On Linux and macOS the setting is not saved, so the startup check runs at every start.

The check needs `curl` or `wget` on `PATH`. If neither is installed, the window says so instead of failing silently.

### Install an update with the script

The app never downloads or installs anything itself. To replace the installed copy, download the new release archive from the release page and unpack it over the old files, or run the update script from a checkout of the repository:

```sh
sh scripts/update.sh --dir "<install-folder>"
```

On Windows, run it with Git for Windows `sh` from the folder that holds `tiny-rf-simulator.exe`:

```sh
sh scripts/update.sh --dir "<install-folder>"
```

The script uses only the tools the release process already assumes: `curl` or `wget`, and `tar` on Linux or `unzip` on Windows. It:

- fetches the newest release for the platform, or the tag you pass with `--tag`;
- checks that the download is the expected archive (the app, `rf-sim-mcp`, `component_data`, and the MinGW runtime DLLs on Windows) and verifies the SHA-256 checksum when the release publishes one;
- refuses to run while `tiny-rf-simulator.exe` is running on Windows;
- stages the files, moves the previous ones into a `.rf-sim-backup-<date>-<time>` folder beside the app, and moves the new ones into place;
- prints the version installed, the files replaced, and how to roll back.

Use `--dry-run` to download and verify without changing anything, and `--no-running-check` to skip the Windows running-app check. The previous files stay in the backup folder until you delete it; to roll back, move them back over the new files.

## Report a bug

Choose **Help > Report an Issue...** to open the GitHub bug-report template in your default browser. The **Issue Report Details** window keeps the template URL available with **Copy report URL** in case the browser does not open. GitHub handles sign-in; review and submit the report there. The simulator does not create issues or send project files, paths, logs, or crash data.

Choose **Help > Preview Environment Summary...** to review the version, operating system, compiler, and build configuration that will help describe the environment. **Copy environment summary** copies those lines for pasting into the template.

## About

**Help > About TRS...** opens the About window: the app name, the version with the git build hash, and the license (Apache License 2.0). **Copy version** copies the version label, so it can be pasted into an issue report.

## Choose a UI font

1. Choose **View > Preferences > UI Font...** to open the Settings window.
2. Pick a family from the **UI font** list. The list holds **Default (built-in)** and every monospaced font the system has installed, sorted by name. Each family appears once, however many styles it has.
3. Choose a **Style** for the family. The list offers only the styles that family has, such as Regular, Light, Italic, or Bold Italic. Each style appears once. Where a family names several faces alike, such as Regular at several weights, each one is labelled with its weight, for example Regular (100). A variable font file appears as one row, at the weight it draws by default. Its other named weights are not separate rows, because the simulator draws the file's default instance. The style sets the body text. Picking a family starts at Regular.
4. Under **Bold text uses**, choose **Bold**. Choose **Medium** where the family has a Medium style; the option does not appear otherwise.
5. Set the **Font size** slider, from 10 to 24 px.
6. Check the **Preview** section. It shows the name of the font in use, a sample line in the body text, and a sample line in bold text.

The font applies to the whole interface as soon as you pick it. Pick **Default (built-in)** to return to the font, style, emphasis, and size the simulator ships with.

Only monospaced fonts are listed, so the numbers in tables and readouts line up in columns. Each family appears once, even when the system reports several styles of it.

## Bold text and size

- The section headings in the Settings window use the bold text face, so you can see the choice there.
- A family without a Bold style uses its Regular style for bold text. The Settings window says so in a note above the list.
- The font size applies to the whole interface, including **Default (built-in)**. It is measured in pixels at 100% scale.
- While you drag the **Font size** slider, the interface keeps its current size. It updates when you release the slider, or once the value has stopped changing for a moment while the slider is still held.

## What is saved

The choice is saved with the simulator's settings, in `app.ini` beside the executable on Windows, so the next start uses the same font, style, bold text choice, and size. Your choice is kept even when it cannot be used right now:

- **A saved font is no longer installed.** The simulator starts with **Default (built-in)**. The Settings window explains this in a note above the list. The saved name stays in `app.ini`, so the font returns the next time it is installed. Picking a font or **Default (built-in)** replaces the saved name.
- **A saved font is installed but cannot be read.** The simulator uses the built-in font and shows a note. The saved name is kept, as above.
- **A font you pick cannot be read.** The font in use stays as it was, and the note says so. Nothing is saved.
- **A saved style is no longer available in its family.** The simulator uses the nearest style the family has, and the note names both styles. The saved style stays in `app.ini`.
- **A saved size is outside 10 to 24 px.** The simulator uses the nearest limit, and the note says so.
- **A preference saved by an earlier version.** A saved family with no style or size loads as that family's Regular and Bold styles at the built-in size.

On Linux the list is built through fontconfig. That path has not been run here, so treat the list as unverified there, and the choice is not saved between runs on Linux (the settings are stored in `app.ini` on Windows only).

## Limits

- Font collections (`.ttc` files) are not listed. A family that is only available as a collection does not appear in the list.
- The size is in pixels at 100% scale. The simulator does not change it for your display's scaling.
- Numeric fields and readout strips are sized from the measured text of the current font. They have not been checked in a wide font, so a much wider font may still need a wider window.
