# Offline tests for scripts/install/install.ps1.
#
# Runs on Windows PowerShell 5.1 or later. The download URLs are stubbed by
# replacing System.Net.WebClient in a proxy module? No: install.ps1 uses
# Invoke-WebRequest, which the test cannot intercept. Instead the test runs
# install.ps1's logic through a copy of the script whose Download function is
# re-pointed at local fixture files by a small text substitution, so no network
# is used and the whole pipeline (checksum, extraction, user-file preservation,
# PATH note, shortcut) is exercised.

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 3

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$Install = Join-Path $ScriptDir "install.ps1"
$Root = Join-Path ([IO.Path]::GetTempPath()) ("rf-sim-install-test-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $Root | Out-Null

function Cleanup {
    if (Test-Path $Root) {
        Remove-Item $Root -Recurse -Force
    }
}
trap {
    Write-Host "FAILED: $($_.Exception.Message) at $($_.InvocationInfo.PositionMessage)"
    Write-Host "test root kept for inspection: $Root"
    exit 1
}
Register-EngineEvent -SourceIdentifier PowerShell.Exiting -Action { Cleanup } | Out-Null

function Fail([string]$Message) {
    Write-Host "FAIL: $Message"
    if (Test-Path (Join-Path $Root "out.log")) {
        Get-Content (Join-Path $Root "out.log") | Write-Host
    }
    Cleanup
    exit 1
}

function Ok([string]$Message) {
    Write-Host "ok - $Message"
}

# ---------------------------------------------------------------- fixtures
$Fixture = Join-Path $Root "fixture"
$AppRoot = Join-Path $Fixture "rf-simulator-windows"
New-Item -ItemType Directory -Path (Join-Path $AppRoot "component_data\library") -Force | Out-Null
Set-Content -Path (Join-Path $AppRoot "tiny-rf-simulator.exe") -Value "new app"
Set-Content -Path (Join-Path $AppRoot "rf-sim-mcp.exe") -Value "new mcp"
foreach ($dll in "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll") {
    Set-Content -Path (Join-Path $AppRoot $dll) -Value "new dll"
}
Set-Content -Path (Join-Path $AppRoot "component_data\library\part.json") -Value '{"part": "fixture"}'
New-Item -ItemType Directory -Path (Join-Path $AppRoot ".agents\skills\using-rf-sim-mcp") -Force | Out-Null
Set-Content -Path (Join-Path $AppRoot ".agents\skills\using-rf-sim-mcp\SKILL.md") -Value "new skill"
Set-Content -Path (Join-Path $AppRoot ".agents\skills\using-rf-sim-mcp\reference.md") -Value "new reference"
$Zip = Join-Path $Fixture "rf-simulator-windows-x86_64.zip"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$Staging = Join-Path $Root "staging"
$Sums = Join-Path $Fixture "SHA256SUMS"

# Rebuild the fixture zip and its SHA256SUMS entry. Remove-Skills stages the
# tree without the .agents folder for the no-skills-tree case.
function Write-FixtureZip {
    param([switch]$NoSkills)
    if (Test-Path $Staging) { Remove-Item $Staging -Recurse -Force }
    New-Item -ItemType Directory -Path $Staging | Out-Null
    Copy-Item (Join-Path $Fixture "rf-simulator-windows") -Destination $Staging -Recurse
    if ($NoSkills) {
        Remove-Item (Join-Path $Staging "rf-simulator-windows\.agents") -Recurse -Force
    }
    if (Test-Path $Zip) { Remove-Item $Zip -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory($Staging, $Zip) | Out-Null
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead($Zip)
        try {
            $hash = ([System.BitConverter]::ToString($sha.ComputeHash($stream))).Replace("-", "").ToLowerInvariant()
        }
        finally {
            $stream.Dispose()
        }
    }
    finally {
        $sha.Dispose()
    }
    Set-Content -Path $Sums -Value "$hash  rf-simulator-windows-x86_64.zip"
    $script:Hash = $hash
}
Write-FixtureZip

$zipCheck = [System.IO.Compression.ZipFile]::OpenRead($Zip)
try {
    # Entry separators differ between Windows PowerShell 5.1 ('\') and
    # PowerShell 7 ('/'); normalize before comparing.
    $entryNames = @($zipCheck.Entries | ForEach-Object { $_.FullName -replace '\\', '/' })
    if ($entryNames -notcontains "rf-simulator-windows/tiny-rf-simulator.exe") {
        Fail "the fixture zip does not hold rf-simulator-windows/tiny-rf-simulator.exe"
    }
}
finally { $zipCheck.Dispose() }

# ------------------------------------------------------- stubbed copy
# Rewrite the Download function body of install.ps1 so each URL maps to a
# fixture file, and LOCALAPPDATA/TEMP to the test root.
$script = Get-Content -LiteralPath $Install -Raw
$stubbed = @'
function Download([string]$Url, [string]$Destination) {
    Write-Host "Downloading $Url ..."
    $map = @{
        "rf-simulator-windows-x86_64.zip" = $env:TRS_FIXTURE_ZIP
        "SHA256SUMS"                      = $env:TRS_FIXTURE_SUMS
    }
    $name = $Url -replace '^.*/', ''
    if (-not $map.ContainsKey($name)) {
        Write-Error "install.ps1: Could not download $Url." -ErrorAction Stop
    }
    Copy-Item -LiteralPath $map[$name] -Destination $Destination -Force
}
'@
$pattern = 'function Download\(\[string\]\$Url, \[string\]\$Destination\) \{[\s\S]*?\n\}'
$patched = [regex]::Replace($script, $pattern, $stubbed.Replace('$', '$$'), 1)
if ($patched -eq $script) { Fail "the Download stub did not apply" }
$PatchedScript = Join-Path $Root "install-patched.ps1"
[System.IO.File]::WriteAllText($PatchedScript, $patched)

$env:TRS_FIXTURE_ZIP = $Zip
$env:TRS_FIXTURE_SUMS = $Sums
$env:TRS_TEST_ROOT = $Root

# Redirect $env:TEMP so downloads land inside the test root (install.ps1 uses
# $env:TEMP for the archive and SUMS).
$OldTemp = $env:TEMP
$env:TEMP = Join-Path $Root "temp"
New-Item -ItemType Directory -Path $env:TEMP -Force | Out-Null

function Run-Install {
    param([string]$Log, [string[]]$Arguments)
    # Child stderr captured with 2>&1 is a terminating error under Stop.
    $ErrorActionPreference = "Continue"
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $PatchedScript @Arguments > (Join-Path $Root $Log) 2>&1
    return $LASTEXITCODE
}

# --------------------------------------------------- fresh install
$InstallDir = Join-Path $Root "install"
$rc = Run-Install "fresh.log" @("-InstallDir", $InstallDir, "-NoPath", "-NoShortcut")
if ($rc -ne 0) { Fail "fresh install failed: $(Get-Content (Join-Path $Root 'fresh.log') -Raw)" }
if (-not (Test-Path (Join-Path $InstallDir "tiny-rf-simulator.exe"))) { Fail "the app was not installed" }
if ((Get-Content (Join-Path $InstallDir "tiny-rf-simulator.exe")) -ne "new app") { Fail "the installed app is not the fixture app" }
if (-not (Test-Path (Join-Path $InstallDir "rf-sim-mcp.exe"))) { Fail "rf-sim-mcp.exe was not installed" }
foreach ($dll in "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll") {
    if (-not (Test-Path (Join-Path $InstallDir $dll))) { Fail "$dll was not installed" }
}
if (-not (Test-Path (Join-Path $InstallDir "component_data\library\part.json"))) { Fail "component_data was not installed" }
Ok "fresh install puts the app, the bridge, the DLLs, and component_data in place"

# --------------------------------------------- upgrade keeps user files
$UpgradeDir = Join-Path $Root "install-upgrade"
New-Item -ItemType Directory -Path (Join-Path $UpgradeDir "layouts") -Force | Out-Null
Set-Content -Path (Join-Path $UpgradeDir "tiny-rf-simulator.exe") -Value "old app"
Set-Content -Path (Join-Path $UpgradeDir "rf_simulator_layout.ini") -Value "old layout ini"
Set-Content -Path (Join-Path $UpgradeDir "layouts\main.ini") -Value "old layout"
Set-Content -Path (Join-Path $UpgradeDir ".tutorial_completed") -Value "done"
Set-Content -Path (Join-Path $UpgradeDir "extension_trust.json") -Value "keep me"
Set-Content -Path (Join-Path $UpgradeDir "app.ini") -Value "old ini"
$rc = Run-Install "upgrade.log" @("-InstallDir", $UpgradeDir, "-NoPath", "-NoShortcut")
if ($rc -ne 0) { Fail "upgrade failed: $(Get-Content (Join-Path $Root 'upgrade.log') -Raw)" }
if ((Get-Content (Join-Path $UpgradeDir "tiny-rf-simulator.exe")) -ne "new app") { Fail "the app was not replaced" }
if ((Get-Content (Join-Path $UpgradeDir "rf_simulator_layout.ini")) -ne "old layout ini") { Fail "rf_simulator_layout.ini was not kept" }
if ((Get-Content (Join-Path $UpgradeDir "layouts\main.ini")) -ne "old layout") { Fail "layouts/ was not kept" }
if ((Get-Content (Join-Path $UpgradeDir ".tutorial_completed")) -ne "done") { Fail ".tutorial_completed was not kept" }
if ((Get-Content (Join-Path $UpgradeDir "extension_trust.json")) -ne "keep me") { Fail "extension_trust.json was not kept" }
if ((Get-Content (Join-Path $UpgradeDir "app.ini")) -ne "old ini") { Fail "app.ini was not kept" }
if ((Get-Content (Join-Path $UpgradeDir "component_data\library\part.json")) -ne '{"part": "fixture"}') { Fail "component_data was not replaced" }
Ok "upgrade replaces the app and keeps the user files"

# --------------------------------------------------------- dry run
$DryDir = Join-Path $Root "install-dry"
New-Item -ItemType Directory -Path $DryDir -Force | Out-Null
Set-Content -Path (Join-Path $DryDir "tiny-rf-simulator.exe") -Value "old app"
$rc = Run-Install "dry.log" @("-InstallDir", $DryDir, "-NoPath", "-NoShortcut", "-DryRun")
if ($rc -ne 0) { Fail "dry run failed" }
$log = Get-Content (Join-Path $Root "dry.log") -Raw
if ($log -notmatch "Dry run") { Fail "dry run did not report its plan" }
if ((Get-Content (Join-Path $DryDir "tiny-rf-simulator.exe")) -ne "old app") { Fail "dry run changed the install" }
Ok "dry run verifies without changing anything"

# ------------------------------------------------- checksum mismatch
$WrongSums = Join-Path $Root "wrong-SHA256SUMS"
Set-Content -Path $WrongSums -Value ("0" * 64 + "  rf-simulator-windows-x86_64.zip")
$env:TRS_FIXTURE_SUMS = $WrongSums
$MismatchDir = Join-Path $Root "install-mismatch"
New-Item -ItemType Directory -Path $MismatchDir -Force | Out-Null
Set-Content -Path (Join-Path $MismatchDir "tiny-rf-simulator.exe") -Value "old app"
$rc = Run-Install "mismatch.log" @("-InstallDir", $MismatchDir, "-NoPath", "-NoShortcut")
if ($rc -eq 0) { Fail "a checksum mismatch was accepted" }
$mlog = Get-Content (Join-Path $Root "mismatch.log") -Raw
if ($mlog -notmatch "Checksum mismatch") { Fail "the mismatch was not named: $mlog" }
if ((Get-Content (Join-Path $MismatchDir "tiny-rf-simulator.exe")) -ne "old app") { Fail "a checksum mismatch changed the install" }
Ok "a checksum mismatch is refused and changes nothing"
$env:TRS_FIXTURE_SUMS = $Sums

# ------------------------------------------- SHA256SUMS without the asset
$OtherSums = Join-Path $Root "other-SHA256SUMS"
Set-Content -Path $OtherSums -Value "$Hash  some-other-file.zip"
$env:TRS_FIXTURE_SUMS = $OtherSums
$rc = Run-Install "noentry.log" @("-InstallDir", $DryDir, "-NoPath", "-NoShortcut")
if ($rc -eq 0) { Fail "a SHA256SUMS without the asset was accepted" }
$nlog = Get-Content (Join-Path $Root "noentry.log") -Raw
if ($nlog -notmatch "no entry for") { Fail "the missing entry was not named: $nlog" }
Ok "a SHA256SUMS without the asset is refused"
$env:TRS_FIXTURE_SUMS = $Sums

# ------------------------------------------------- running app refusal
# install.ps1 checks Get-Process tiny-rf-simulator; start a same-named process
# from a copied .cmd so the name matches without touching the real app.
$ProcDir = Join-Path $Root "proc"
New-Item -ItemType Directory -Path $ProcDir -Force | Out-Null
Copy-Item "$env:SystemRoot\System32\cmd.exe" -Destination (Join-Path $ProcDir "tiny-rf-simulator.exe")
$proc = Start-Process -FilePath (Join-Path $ProcDir "tiny-rf-simulator.exe") -ArgumentList "/c", "ping -n 30 127.0.0.1 > nul" -PassThru -WindowStyle Hidden
try {
    Start-Sleep -Milliseconds 800
    $RunningDir = Join-Path $Root "install-running"
    New-Item -ItemType Directory -Path $RunningDir -Force | Out-Null
    $rc = Run-Install "running.log" @("-InstallDir", $RunningDir, "-NoPath", "-NoShortcut")
    if ($rc -eq 0) { Fail "install ran while tiny-rf-simulator.exe was running" }
    $rlog = Get-Content (Join-Path $Root "running.log") -Raw
    if ($rlog -notmatch "is running") { Fail "the running-app refusal was not named: $rlog" }
    Ok "a running tiny-rf-simulator.exe is refused"
}
finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}

# ------------------------------------------------------ PATH update
$EnvUser = "HKCU:\Environment"
$oldPath = [Environment]::GetEnvironmentVariable("Path", "User")
try {
    $PathDir = Join-Path $Root "install-path"
    $rc = Run-Install "path.log" @("-InstallDir", $PathDir, "-NoShortcut")
    if ($rc -ne 0) { Fail "the PATH run failed" }
    $newPath = [Environment]::GetEnvironmentVariable("Path", "User")
    if (($newPath -split ';') -notcontains $PathDir) { Fail "the install dir was not added to the user PATH" }
    $plog = Get-Content (Join-Path $Root "path.log") -Raw
    if ($plog -notmatch "modified your PATH") { Fail "the modified-PATH note was not printed" }
    Ok "the user PATH is updated with the standard note"
}
finally {
    [Environment]::SetEnvironmentVariable("Path", $oldPath, "User")
}

# ---------------------------------------------------- shortcut creation
$ShortcutDir = Join-Path $Root "install-shortcut"
$rc = Run-Install "shortcut.log" @("-InstallDir", $ShortcutDir, "-NoPath")
if ($rc -ne 0) { Fail "the shortcut run failed" }
$slog = Get-Content (Join-Path $Root "shortcut.log") -Raw
if ($slog -notmatch "Start Menu shortcut created") { Fail "the shortcut was not created: $slog" }
$lnk = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Tiny RF Simulator.lnk"
if (-not (Test-Path $lnk)) { Fail "the .lnk file is missing" }
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($lnk)
if ($shortcut.TargetPath -ne (Join-Path $ShortcutDir "tiny-rf-simulator.exe")) { Fail "the shortcut does not point at the app" }
Ok "the Start Menu shortcut is created and points at the app"
Remove-Item $lnk -Force

# --------------------------------------------------- skills: default location
# install.ps1 defaults to %USERPROFILE%\.agents\skills; point USERPROFILE at a
# test folder for one run so the real profile is never touched.
$OldProfile = $env:USERPROFILE
try {
    $ProfileDir = Join-Path $Root "profile"
    New-Item -ItemType Directory -Path $ProfileDir | Out-Null
    $env:USERPROFILE = $ProfileDir
    $DefaultSkillsDir = Join-Path $Root "install-default"
    New-Item -ItemType Directory -Path $DefaultSkillsDir | Out-Null
    $rc = Run-Install "skills-default.log" @("-InstallDir", $DefaultSkillsDir, "-NoPath", "-NoShortcut")
    if ($rc -ne 0) { Fail "the default-skills run failed: $(Get-Content (Join-Path $Root 'skills-default.log') -Raw)" }
    if ((Get-Content (Join-Path $ProfileDir ".agents\skills\using-rf-sim-mcp\SKILL.md")) -ne "new skill") {
        Fail "the shipped skill was not installed into the default skills dir"
    }
    if ((Get-Content (Join-Path $ProfileDir ".agents\skills\using-rf-sim-mcp\reference.md")) -ne "new reference") {
        Fail "the skill's reference.md was not installed"
    }
}
finally {
    $env:USERPROFILE = $OldProfile
}
Ok "the default skills dir is %USERPROFILE%\.agents\skills"

# ------------------------------------------------ skills: -SkillsDir override
$SkillsOverride = Join-Path $Root "skills-override"
New-Item -ItemType Directory -Path (Join-Path $SkillsOverride "third-party") -Force | Out-Null
Set-Content -Path (Join-Path $SkillsOverride "third-party\SKILL.md") -Value "foreign"
$OverrideDir = Join-Path $Root "install-override"
New-Item -ItemType Directory -Path $OverrideDir | Out-Null
$rc = Run-Install "skills-override.log" @("-InstallDir", $OverrideDir, "-SkillsDir", $SkillsOverride, "-NoPath", "-NoShortcut")
if ($rc -ne 0) { Fail "the -SkillsDir run failed: $(Get-Content (Join-Path $Root 'skills-override.log') -Raw)" }
if ((Get-Content (Join-Path $SkillsOverride "using-rf-sim-mcp\SKILL.md")) -ne "new skill") {
    Fail "-SkillsDir was not honored"
}
if ((Get-Content (Join-Path $SkillsOverride "third-party\SKILL.md")) -ne "foreign") {
    Fail "a third-party skill was removed by the -SkillsDir run"
}
Ok "-SkillsDir installs the skills elsewhere and keeps third-party skills"

# --------------------------------------------------- skills: env override
$SkillsEnv = Join-Path $Root "skills-env"
$EnvDir = Join-Path $Root "install-env"
New-Item -ItemType Directory -Path $EnvDir | Out-Null
$env:RF_SIM_SKILLS_DIR = $SkillsEnv
$rc = Run-Install "skills-env.log" @("-InstallDir", $EnvDir, "-NoPath", "-NoShortcut")
if ($rc -ne 0) { Fail "the env-override run failed: $(Get-Content (Join-Path $Root 'skills-env.log') -Raw)" }
if ((Get-Content (Join-Path $SkillsEnv "using-rf-sim-mcp\SKILL.md")) -ne "new skill") {
    Fail "RF_SIM_SKILLS_DIR was not honored"
}
Remove-Item Env:\RF_SIM_SKILLS_DIR
Ok "RF_SIM_SKILLS_DIR installs the skills elsewhere"

# ------------------------------------- skills: upgrade keeps everything else
$SkillsUpgrade = Join-Path $Root "skills-upgrade"
New-Item -ItemType Directory -Path (Join-Path $SkillsUpgrade "using-rf-sim-mcp") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $SkillsUpgrade "third-party") -Force | Out-Null
Set-Content -Path (Join-Path $SkillsUpgrade "using-rf-sim-mcp\SKILL.md") -Value "old skill"
Set-Content -Path (Join-Path $SkillsUpgrade "using-rf-sim-mcp\my-notes.md") -Value "my notes"
Set-Content -Path (Join-Path $SkillsUpgrade "third-party\SKILL.md") -Value "foreign"
$UpgradeSkillsDir = Join-Path $Root "install-upgrade-skills"
New-Item -ItemType Directory -Path $UpgradeSkillsDir | Out-Null
$rc = Run-Install "skills-upgrade.log" @("-InstallDir", $UpgradeSkillsDir, "-SkillsDir", $SkillsUpgrade, "-NoPath", "-NoShortcut")
if ($rc -ne 0) { Fail "the skills upgrade failed: $(Get-Content (Join-Path $Root 'skills-upgrade.log') -Raw)" }
if ((Get-Content (Join-Path $SkillsUpgrade "using-rf-sim-mcp\SKILL.md")) -ne "new skill") {
    Fail "the shipped skill was not updated on upgrade"
}
if ((Get-Content (Join-Path $SkillsUpgrade "using-rf-sim-mcp\my-notes.md")) -ne "my notes") {
    Fail "an extra user file inside the shipped skill was removed"
}
if ((Get-Content (Join-Path $SkillsUpgrade "third-party\SKILL.md")) -ne "foreign") {
    Fail "a third-party skill was removed on upgrade"
}
Ok "upgrade updates the shipped skill and keeps the rest"

# ------------------------------------------ skills: archive without a tree
Write-FixtureZip -NoSkills
$NoSkillsDir = Join-Path $Root "install-no-skills"
New-Item -ItemType Directory -Path $NoSkillsDir | Out-Null
$rc = Run-Install "skills-absent.log" @("-InstallDir", $NoSkillsDir, "-SkillsDir", $SkillsUpgrade, "-NoPath", "-NoShortcut")
if ($rc -ne 0) { Fail "install without a skills tree failed: $(Get-Content (Join-Path $Root 'skills-absent.log') -Raw)" }
$alog = Get-Content (Join-Path $Root "skills-absent.log") -Raw
if ($alog -notmatch "ships no agent skills") { Fail "the no-skills note was not printed: $alog" }
if ((Get-Content (Join-Path $SkillsUpgrade "using-rf-sim-mcp\SKILL.md")) -ne "new skill") {
    Fail "the no-skills run changed the skills dir"
}
Write-FixtureZip
Ok "an archive without a skills tree is noted, not fatal"

# ------------------------------------------------- skills: dry run
$DrySkillsDir = Join-Path $Root "install-dry-skills"
New-Item -ItemType Directory -Path $DrySkillsDir | Out-Null
$rc = Run-Install "skills-dry.log" @("-InstallDir", $DrySkillsDir, "-SkillsDir", $SkillsUpgrade, "-NoPath", "-NoShortcut", "-DryRun")
if ($rc -ne 0) { Fail "the skills dry run failed" }
$dlog = Get-Content (Join-Path $Root "skills-dry.log") -Raw
if ($dlog -notmatch "Agent skills that would be installed") { Fail "the dry run did not report the skills plan: $dlog" }
if ((Get-Content (Join-Path $SkillsUpgrade "using-rf-sim-mcp\SKILL.md")) -ne "new skill") {
    Fail "the dry run changed the skills dir"
}
Ok "dry run reports the skills plan without touching anything"

# ------------------------------------------------------------ versioned URL
$rc = Run-Install "version.log" @("-InstallDir", $DryDir, "-NoPath", "-NoShortcut", "-DryRun", "-Version", "1.2.3")
if ($rc -ne 0) { Fail "the versioned dry run failed" }
$vlog = Get-Content (Join-Path $Root "version.log") -Raw
if ($vlog -notmatch "download/v1\.2\.3/") { Fail "the version URL was not used: $vlog" }
Ok "-Version 1.2.3 downloads from the versioned release URL"

# ---------------------------------------------------------------- cleanup
$env:TEMP = $OldTemp
Remove-Item Env:\TRS_FIXTURE_ZIP -ErrorAction SilentlyContinue
Remove-Item Env:\TRS_FIXTURE_SUMS -ErrorAction SilentlyContinue
Remove-Item Env:\TRS_TEST_ROOT -ErrorAction SilentlyContinue
Remove-Item Env:\RF_SIM_SKILLS_DIR -ErrorAction SilentlyContinue
Cleanup
Write-Host "install.ps1 tests passed"
