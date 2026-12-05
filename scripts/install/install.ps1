# Install Tiny RF Simulator on Windows from a published release.
#
# Downloads the release zip and SHA256SUMS, verifies the checksum, and installs
# into %LOCALAPPDATA%\rf-simulator. Files the app writes beside the executable
# (layouts, tutorial marker, extension trust, app.ini) are kept on upgrade.
#
# Runs on Windows PowerShell 5.1 or later.

param(
    [string]$Version = "",
    [string]$InstallDir = "",
    [string]$SkillsDir = "",
    [switch]$DryRun,
    [switch]$NoPath,
    [switch]$NoShortcut,
    [switch]$Help
)

$ErrorActionPreference = "Stop"

$Repo = "striderZA/Tiny-RF-Simulator"
$DownloadRoot = "https://github.com/$Repo/releases"
$Asset = "rf-simulator-windows-x86_64.zip"

# Files the app keeps beside the executable (docs/install.md "Files the app
# writes", plus app.ini). They survive an upgrade.
$UserFiles = @("rf_simulator_layout.ini", "layouts", ".tutorial_completed",
    "extension_trust.json", "app.ini")

function Usage {
@"
Usage: install.ps1 [options]

Installs the newest Tiny RF Simulator release for Windows into
%LOCALAPPDATA%\rf-simulator. The release's agent skills are installed into
%USERPROFILE%\.agents\skills; a skill the release ships is updated, skills
you added yourself are left alone.

Options:
  -Version X.Y.Z    Install a specific release version instead of the newest one.
  -InstallDir DIR   Install into DIR instead of %LOCALAPPDATA%\rf-simulator.
  -SkillsDir DIR    Install agent skills into DIR instead of %USERPROFILE%\.agents\skills
                    (or the RF_SIM_SKILLS_DIR environment variable).
  -DryRun           Download and verify, then print what would happen.
  -NoPath           Do not add the install folder to your user PATH.
  -NoShortcut       Do not create a Start Menu shortcut.
  -Help             Show this help.
"@
}

function Die([string]$Message) {
    Write-Error "install.ps1: $Message"
    exit 1
}

if ($Help) {
    Usage
    exit 0
}

if (-not $env:LOCALAPPDATA -or -not (Test-Path -LiteralPath $env:LOCALAPPDATA -PathType Container)) {
    Die "LOCALAPPDATA is not set; this script needs a normal Windows user profile."
}

if (-not $InstallDir) {
    $InstallDir = Join-Path $env:LOCALAPPDATA "rf-simulator"
}

if (-not $SkillsDir) {
    if ($env:RF_SIM_SKILLS_DIR) {
        $SkillsDir = $env:RF_SIM_SKILLS_DIR
    }
    else {
        $SkillsDir = Join-Path $env:USERPROFILE ".agents\skills"
    }
}

if ($Version) {
    if ($Version -notmatch '^[vV]?[0-9]+\.[0-9]+\.[0-9]+([-+][0-9A-Za-z.+-]+)?$') {
        Die "'$Version' is not a release version like 1.2.3."
    }
    $Tag = $Version
    if ($Tag -notmatch '^[vV]') { $Tag = "v$Tag" }
    $AssetUrl = "$DownloadRoot/download/$Tag/$Asset"
}
else {
    # Always resolves to the newest published release.
    $AssetUrl = "$DownloadRoot/latest/download/$Asset"
}

# Windows PowerShell 5.1 defaults to TLS 1.0/1.1 for some configurations;
# GitHub requires TLS 1.2. Force it before any download.
if (-not ([Net.ServicePointManager]::SecurityProtocol -band [Net.SecurityProtocolType]::Tls12)) {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
}

function Download([string]$Url, [string]$Destination) {
    Write-Host "Downloading $Url ..."
    try {
        Invoke-WebRequest -Uri $Url -OutFile $Destination -UseBasicParsing
    }
    catch {
        Die "Could not download $Url. $($_.Exception.Message)"
    }
}

Download $AssetUrl (Join-Path $env:TEMP $Asset)
$Archive = Join-Path $env:TEMP $Asset

# Checksums come from the same release as the asset, so a pinned -Version is
# never verified against a different release's sums.
if ($Tag) {
    $SumsUrl = "$DownloadRoot/download/$Tag/SHA256SUMS"
}
else {
    $SumsUrl = "$DownloadRoot/latest/download/SHA256SUMS"
}
Download $SumsUrl (Join-Path $env:TEMP "SHA256SUMS")
$Sums = Join-Path $env:TEMP "SHA256SUMS"

$expected = $null
foreach ($line in Get-Content -LiteralPath $Sums) {
    # <64 hex>  <name>
    if ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
        $name = $Matches[2].Trim()
        if ($name -eq $Asset) {
            $expected = $Matches[1]
            break
        }
    }
}
if (-not $expected) {
    Die "SHA256SUMS has no entry for $Asset."
}

# Hashed through the .NET API rather than Get-FileHash: the cmdlet lives in
# Microsoft.PowerShell.Utility, which some machines' PSModulePath shadows with
# the PowerShell 7 copy that PowerShell 5.1 cannot load. Streamed, like
# Get-FileHash, so a large archive is not held in memory whole.
$sha = [System.Security.Cryptography.SHA256]::Create()
try {
    $stream = [System.IO.File]::OpenRead($Archive)
    try {
        $actual = ([System.BitConverter]::ToString($sha.ComputeHash($stream))).Replace("-", "").ToLowerInvariant()
    }
    finally {
        $stream.Dispose()
    }
}
finally {
    $sha.Dispose()
}
if ($actual -ne $expected.ToLowerInvariant()) {
    Die "Checksum mismatch for ${Asset}: the download is corrupt. Nothing was changed."
}
Write-Host "Checksum verified."

Add-Type -AssemblyName System.IO.Compression.FileSystem
try {
    $zip = [System.IO.Compression.ZipFile]::OpenRead($Archive)
}
catch {
    Die "The download is not a valid .zip archive. $($_.Exception.Message)"
}
try {
    $names = @($zip.Entries | ForEach-Object { $_.FullName -replace '\\', '/' })
    $appRoot = "rf-simulator-windows/"
    $required = @("tiny-rf-simulator.exe", "rf-sim-mcp.exe",
        "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")
    foreach ($name in $required) {
        if ($names -notcontains ($appRoot + $name)) {
            Die "The archive is missing $appRoot$name."
        }
    }
    if (-not ($names | Where-Object { $_ -like ($appRoot + "component_data/library/*") })) {
        Die "The archive has no component_data/library folder."
    }
    $Extract = Join-Path $env:TEMP ("rf-sim-install-" + [Guid]::NewGuid().ToString("N"))
}
finally {
    $zip.Dispose()
}

if ($DryRun) {
    $what = if ($Version) { $Version } else { "the newest release" }
    Write-Host "Dry run: verified $what, would install it into $InstallDir."
    Write-Host "Files that would be installed: tiny-rf-simulator.exe, rf-sim-mcp.exe, the runtime DLLs, component_data."
    if ($names | Where-Object { $_ -like ($appRoot + ".agents/skills/*") }) {
        Write-Host "Agent skills that would be installed into $SkillsDir."
    }
    else {
        Write-Host "This release ships no agent skills."
    }
    exit 0
}

if (Test-Path -LiteralPath $InstallDir -PathType Leaf) {
    Die "$InstallDir exists and is a file."
}

# The app must not be running while its files are replaced.
$running = Get-Process -Name "tiny-rf-simulator", "rf-sim-mcp" -ErrorAction SilentlyContinue
if ($running) {
    Die "Tiny RF Simulator is running (tiny-rf-simulator.exe or rf-sim-mcp.exe). Close it and run this install again."
}

Write-Host "Extracting..."
New-Item -ItemType Directory -Path $Extract -Force | Out-Null
try {
    [System.IO.Compression.ZipFile]::ExtractToDirectory($Archive, $Extract)
}
catch {
    Die "Could not extract the archive. $($_.Exception.Message)"
}
$Source = Join-Path $Extract "rf-simulator-windows"

New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null

# Keep files the app wrote beside the executable across the upgrade: move each
# one out, install the new tree, move it back. A folder (layouts/) is moved
# whole; nothing is merged file by file.
$KeptDir = Join-Path $env:TEMP ("rf-sim-kept-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $KeptDir -Force | Out-Null
$KeptList = @()
foreach ($item in $UserFiles) {
    $existing = Join-Path $InstallDir $item
    if (Test-Path -LiteralPath $existing) {
        Move-Item -LiteralPath $existing -Destination (Join-Path $KeptDir $item) -Force
        $KeptList += $item
    }
}

foreach ($item in (Get-ChildItem -LiteralPath $Source -Force)) {
    # The agent skills tree installs into the skills directory, not beside
    # the executable.
    if ($item.Name -eq ".agents") { continue }
    $dest = Join-Path $InstallDir $item.Name
    if (Test-Path -LiteralPath $dest) {
        try {
            Remove-Item -LiteralPath $dest -Recurse -Force
        }
        catch {
            foreach ($kept in $KeptList) {
                $keptDest = Join-Path $InstallDir $kept
                if (-not (Test-Path -LiteralPath $keptDest)) {
                    Move-Item -LiteralPath (Join-Path $KeptDir $kept) -Destination $keptDest -Force
                }
            }
            Die "Could not replace $dest. $($_.Exception.Message)"
        }
    }
    Move-Item -LiteralPath $item.FullName -Destination $dest -Force
}

foreach ($kept in $KeptList) {
    $keptDest = Join-Path $InstallDir $kept
    if (Test-Path -LiteralPath $keptDest) {
        Write-Host "Note: the new release ships its own $kept; the previous copy is still in $KeptDir."
    }
    else {
        Move-Item -LiteralPath (Join-Path $KeptDir $kept) -Destination $keptDest -Force
    }
}

# Install the release's agent skills into the skills directory. A skill the
# release ships is updated file by file (extra files you keep inside a shipped
# skill folder survive), skills you added yourself are untouched, and nothing
# in the skills directory is ever deleted.
$SkillsSrc = Join-Path $Source ".agents\skills"
if (Test-Path -LiteralPath $SkillsSrc) {
    $children = @(Get-ChildItem -LiteralPath $SkillsSrc -Force)
    if ($children.Count -eq 0) {
        Die "The release's agent-skills folder is empty."
    }
    foreach ($child in $children) {
        if (-not $child.PSIsContainer) {
            Die "Unexpected file $($child.Name) in the agent-skills folder."
        }
        $skillDest = Join-Path $SkillsDir $child.Name
        if (Test-Path -LiteralPath $skillDest -PathType Leaf) {
            Die "$skillDest exists and is not a skill folder; move it away and run this install again."
        }
        New-Item -ItemType Directory -Path $skillDest -Force | Out-Null
        foreach ($entry in (Get-ChildItem -LiteralPath $child.FullName -Force)) {
            Copy-Item -LiteralPath $entry.FullName -Destination $skillDest -Recurse -Force
        }
    }
    Write-Host "Agent skills installed into $SkillsDir."
}
else {
    Write-Host "This release ships no agent skills; nothing was installed there."
}

# User PATH update: Idempotent, user scope only, and the standard
# "modified your PATH" note after the change.
$PathNote = "install.ps1 has modified your PATH. Restart your terminal (or sign out and back in) for the change to take effect."
if (-not $NoPath) {
    $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
    if (-not $userPath) { $userPath = "" }
    $entries = $userPath -split ';' | Where-Object { $_ }
    if ($entries -notcontains $InstallDir) {
        $newPath = if ($userPath) { $userPath.TrimEnd(';') + ';' + $InstallDir } else { $InstallDir }
        [Environment]::SetEnvironmentVariable("Path", $newPath, "User")
        Write-Host $PathNote
    }
}

# Optional Start Menu shortcut. Only when the folder is there; skip quietly
# otherwise so the install still succeeds on stripped-down systems.
if (-not $NoShortcut) {
    $startMenu = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
    if (Test-Path -LiteralPath $startMenu -PathType Container) {
        $shell = New-Object -ComObject WScript.Shell
        $lnk = $shell.CreateShortcut((Join-Path $startMenu "Tiny RF Simulator.lnk"))
        $lnk.TargetPath = Join-Path $InstallDir "tiny-rf-simulator.exe"
        $lnk.WorkingDirectory = $InstallDir
        $lnk.Save()
        Write-Host "Start Menu shortcut created."
    }
    else {
        Write-Host "Start Menu folder not found; skipping the shortcut."
    }
}

$what = if ($Version) { $Version } else { "the newest release" }
Write-Host "Installed Tiny RF Simulator $what into $InstallDir."
Write-Host "Run it with tiny-rf-simulator.exe in that folder, or from the Start Menu."

# Clean up the downloaded archive and extracted tree.
Remove-Item -LiteralPath $Archive -Force
Remove-Item -LiteralPath $Sums -Force
Remove-Item -LiteralPath $Extract -Recurse -Force
if (Test-Path -LiteralPath $KeptDir) {
    Remove-Item -LiteralPath $KeptDir -Recurse -Force
}
