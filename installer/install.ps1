# Installs (or removes) the Automation -> Assetto Corsa exporter from the unzipped release.
#
# Run it through Install.bat / Uninstall.bat beside it, which start PowerShell with the
# execution policy relaxed for this one script only. Plain ASCII on purpose: Windows
# PowerShell 5.1 reads a file without a byte order mark in the system code page.
#
# What goes where:
#   plugin\acExporter_x64.dll, _x86.dll -> <Automation>\UE427\AutomationGame\Content\ExportPlugins
#   acApps\acTweakerDriver, acTweakerFlames -> <Assetto Corsa>\apps\lua
#   acTweaker\ -> %LOCALAPPDATA%\acExporter\acTweaker, plus a Start menu shortcut to acTweaker.exe
#
# Automation and Assetto Corsa are found through Steam (the registry, then every library in
# libraryfolders.vdf); a folder picker opens for either one that is not found. Nothing is
# deleted on install - files are copied over, so acTweaker keeps its settings and recordings,
# and the in-game apps keep anything they saved. Exported cars are never touched.
#
# For testing: -DryRun reports without copying; -AutomationDir / -AcDir / -ToolsDir point the
# install somewhere else, -ShortcutDir the Start menu shortcut; -NoPause skips the closing "press Enter".
#
# For acTweaker's updater: -WaitPid waits for that process (the acTweaker that started the update)
# to close before anything is copied, since a running acTweaker.exe cannot be overwritten;
# -Relaunch starts the newly installed acTweaker at the end.

param(
    [switch]$Uninstall,
    [switch]$DryRun,
    [switch]$NoPause,
    [string]$AutomationDir = '',
    [string]$AcDir = '',
    [string]$ToolsDir = '',
    [string]$ShortcutDir = '',
    [int]$WaitPid = 0,
    [switch]$Relaunch
)

$ErrorActionPreference = 'Stop'
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$PluginFiles = @('acExporter_x64.dll', 'acExporter_x86.dll')
$Apps = @('acTweakerDriver', 'acTweakerFlames')
if ($ShortcutDir -eq '') { $ShortcutDir = [Environment]::GetFolderPath('Programs') }
$ShortcutPath = Join-Path $ShortcutDir 'acTweaker.lnk'
if ($ToolsDir -eq '') { $ToolsDir = Join-Path $env:LOCALAPPDATA 'acExporter' }

function Say([string]$text) { Write-Host $text }
function Step([string]$text) { Write-Host ''; Write-Host $text -ForegroundColor Cyan }
function Warn([string]$text) { Write-Host $text -ForegroundColor Yellow }

function Finish([int]$code) {
    if (-not $NoPause) { Write-Host ''; Read-Host 'Press Enter to close' | Out-Null }
    exit $code
}

# ---------------------------------------------------------------- finding the games

function Get-SteamLibraries {
    $libs = New-Object System.Collections.Generic.List[string]
    $steam = $null
    try { $steam = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -Name SteamPath -ErrorAction Stop).SteamPath } catch {}
    if (-not $steam) { return $libs }
    $steam = $steam -replace '/', '\'
    $libs.Add($steam)
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path -LiteralPath $vdf) {
        foreach ($line in [IO.File]::ReadAllLines($vdf)) {
            if ($line -match '^\s*"path"\s*"(.+)"\s*$') {
                $p = $Matches[1] -replace '\\\\', '\'
                if (-not ($libs -contains $p)) { $libs.Add($p) }
            }
        }
    }
    return $libs
}

function Find-Game([string]$folder, [string]$marker) {
    foreach ($lib in (Get-SteamLibraries)) {
        $dir = Join-Path $lib ('steamapps\common\' + $folder)
        if (Test-Path -LiteralPath (Join-Path $dir $marker)) { return $dir }
    }
    return $null
}

function Pick-Folder([string]$what, [string]$marker) {
    Warn ("Could not find " + $what + " through Steam. Pick its install folder (the one containing " + $marker + ").")
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
    $dialog.Description = 'Select the ' + $what + ' install folder'
    while ($true) {
        if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { return $null }
        if (Test-Path -LiteralPath (Join-Path $dialog.SelectedPath $marker)) { return $dialog.SelectedPath }
        Warn ($dialog.SelectedPath + ' does not contain ' + $marker + ' - try again, or cancel to skip.')
    }
}

$AutomationMarker = 'UE427\AutomationGame'
$AcMarker = 'content\cars'

# ---------------------------------------------------------------- copying, with the one lock we know about

function Copy-Locked([string]$source, [string]$target) {
    if ($DryRun) { Say ('  would copy ' + (Split-Path -Leaf $source) + ' -> ' + $target); return }
    while ($true) {
        try {
            Copy-Item -LiteralPath $source -Destination $target -Force
            try { Unblock-File -LiteralPath $target } catch {}
            Say ('  ' + (Split-Path -Leaf $source))
            return
        } catch [System.IO.IOException] {
            # Automation holds export plugins open only while its EXPORT MENU is open.
            Warn ('  ' + (Split-Path -Leaf $source) + ' is in use. Close the export menu in Automation (the game itself can stay open),')
            Read-Host '  then press Enter to try again' | Out-Null
        }
    }
}

function Copy-Tree([string]$source, [string]$target) {
    if ($DryRun) { Say ('  would copy ' + $source + ' -> ' + $target); return }
    New-Item -ItemType Directory -Force -Path $target | Out-Null
    Copy-Item -Path (Join-Path $source '*') -Destination $target -Recurse -Force
    Get-ChildItem -LiteralPath $target -Recurse -File | ForEach-Object { try { Unblock-File -LiteralPath $_.FullName } catch {} }
}

function Remove-IfThere([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return }
    if ($DryRun) { Say ('  would remove ' + $path); return }
    while ($true) {
        try { Remove-Item -LiteralPath $path -Recurse -Force; Say ('  removed ' + $path); return }
        catch [System.IO.IOException] {
            Warn ('  ' + $path + ' is in use - close the export menu in Automation, or acTweaker,')
            Read-Host '  then press Enter to try again' | Out-Null
        }
    }
}

# ---------------------------------------------------------------- the version, for the banner

$Version = ''
$versionFile = Join-Path $Here 'acTweaker\version.py'
if (Test-Path -LiteralPath $versionFile) {
    $m = Select-String -LiteralPath $versionFile -Pattern "VERSION = '([^']+)'" | Select-Object -First 1
    if ($m) { $Version = $m.Matches[0].Groups[1].Value }
}

Write-Host ''
Write-Host ('Automation -> Assetto Corsa exporter ' + $Version) -ForegroundColor Green
if ($DryRun) { Warn 'DRY RUN - nothing will be copied or removed.' }

# ---------------------------------------------------------------- started by acTweaker's updater

if ($WaitPid -gt 0) {
    $proc = Get-Process -Id $WaitPid -ErrorAction SilentlyContinue
    if ($proc) {
        Say '  Waiting for acTweaker to close...'
        try { $proc | Wait-Process -Timeout 60 -ErrorAction Stop } catch {}
        if (Get-Process -Id $WaitPid -ErrorAction SilentlyContinue) {
            Warn '  acTweaker is still open. Close it, then press Enter to carry on.'
            Read-Host '  ' | Out-Null
        }
    }
}

# ---------------------------------------------------------------- where

if ($AutomationDir -eq '') { $AutomationDir = Find-Game 'Automation' $AutomationMarker }
if (-not $AutomationDir) { $AutomationDir = Pick-Folder 'Automation' $AutomationMarker }
if ($AcDir -eq '') { $AcDir = Find-Game 'assettocorsa' $AcMarker }
if (-not $AcDir) { $AcDir = Pick-Folder 'Assetto Corsa' $AcMarker }

$PluginDir = if ($AutomationDir) { Join-Path $AutomationDir 'UE427\AutomationGame\Content\ExportPlugins' } else { $null }
$AppsDir = if ($AcDir) { Join-Path $AcDir 'apps\lua' } else { $null }
$TweakerDir = Join-Path $ToolsDir 'acTweaker'

Say ''
Say ('  Automation:     ' + $(if ($AutomationDir) { $AutomationDir } else { 'not found - plugin skipped' }))
Say ('  Assetto Corsa:  ' + $(if ($AcDir) { $AcDir } else { 'not found - in-game apps skipped' }))
Say ('  acTweaker:      ' + $TweakerDir)

# ---------------------------------------------------------------- uninstall

if ($Uninstall) {
    Step 'Removing the exporter (exported cars are not touched)'
    if ($PluginDir) { foreach ($f in $PluginFiles) { Remove-IfThere (Join-Path $PluginDir $f) } }
    if ($AppsDir) { foreach ($a in $Apps) { Remove-IfThere (Join-Path $AppsDir $a) } }
    Remove-IfThere $TweakerDir
    Remove-IfThere $ShortcutPath
    if ((Test-Path -LiteralPath $ToolsDir) -and -not (Get-ChildItem -LiteralPath $ToolsDir -Force | Select-Object -First 1)) { Remove-IfThere $ToolsDir }
    Step 'Done.'
    Finish 0
}

# ---------------------------------------------------------------- install

if ($PluginDir) {
    Step 'The export plugin, into Automation'
    if (-not $DryRun) { New-Item -ItemType Directory -Force -Path $PluginDir | Out-Null }
    foreach ($f in $PluginFiles) {
        $src = Join-Path $Here ('plugin\' + $f)
        if (Test-Path -LiteralPath $src) { Copy-Locked $src (Join-Path $PluginDir $f) }
    }
}

if ($AppsDir) {
    Step 'The two in-game apps, into Assetto Corsa'
    foreach ($a in $Apps) {
        $src = Join-Path $Here ('acApps\' + $a)
        if (Test-Path -LiteralPath $src) { Copy-Tree $src (Join-Path $AppsDir $a); if (-not $DryRun) { Say ('  ' + $a) } }
    }
    $manifest = Join-Path $AcDir 'extension\config\data_manifest.ini'
    $csp = $null
    if (Test-Path -LiteralPath $manifest) {
        $m = Select-String -LiteralPath $manifest -Pattern '^SHADERS_PATCH=(.+)$' | Select-Object -First 1
        if ($m) { $csp = $m.Matches[0].Groups[1].Value.Trim() }
    }
    if ($csp) { Say ('  Custom Shaders Patch ' + $csp + ' found.') }
    else { Warn '  Custom Shaders Patch was not found. The cars need it for their dash, lights and moving parts - install it through Content Manager.' }
}

Step 'acTweaker, the companion tool'
# The release ships acTweaker.exe, Python inside it. A copy of the sources (acTweaker.bat and the
# .py files) still installs and runs, but then needs Python 3 of the user's own.
$Packaged = Test-Path -LiteralPath (Join-Path $Here 'acTweaker\acTweaker.exe')
Copy-Tree (Join-Path $Here 'acTweaker') $TweakerDir
if (-not $DryRun) {
    Say ('  ' + $TweakerDir)
    $shell = New-Object -ComObject WScript.Shell
    $link = $shell.CreateShortcut($ShortcutPath)
    $link.TargetPath = Join-Path $TweakerDir $(if ($Packaged) { 'acTweaker.exe' } else { 'acTweaker.bat' })
    $link.WorkingDirectory = $TweakerDir
    $link.Description = 'acTweaker - engine sound, props and packaging for exported cars'
    $link.Save()
    Say '  Start menu shortcut: acTweaker'
} else { Say ('  would create the Start menu shortcut ' + $ShortcutPath) }

if (-not $Packaged) {
    $python = $null
    foreach ($cmd in @('py', 'python')) {
        if (Get-Command $cmd -ErrorAction SilentlyContinue) {
            try {
                $out = if ($cmd -eq 'py') { & py -3 --version 2>&1 } else { & python --version 2>&1 }
                if ("$out" -match 'Python 3') { $python = "$out"; break }
            } catch {}
        }
    }
    if ($python) { Say ('  ' + $python + ' found.') }
    else { Warn '  Python 3 was not found. This copy of acTweaker needs it (python.org - tick "Add python.exe to PATH" when installing). Exporting cars does not.' }
}

Step 'Done.'
if ($PluginDir) { Say '  In Automation, the exporter appears as "Assetto Corsa" in the export menu.' }
if ($AppsDir) { Say '  In Assetto Corsa, enable the two apps in Content Manager: Settings > Custom Shaders Patch > Lua apps.' }
if ($WaitPid -gt 0) { Say '  Re-export your cars from Automation to get this version''s fixes - cars already exported keep the old ones.' }
if ($Relaunch -and -not $DryRun) {
    $exe = Join-Path $TweakerDir $(if ($Packaged) { 'acTweaker.exe' } else { 'acTweaker.bat' })
    if (Test-Path -LiteralPath $exe) {
        Say '  Starting acTweaker again.'
        Start-Process -FilePath $exe -WorkingDirectory $TweakerDir
    }
}
Finish 0
