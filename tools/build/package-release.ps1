<#
.SYNOPSIS
Puts the built program into the two files that are published: a portable archive and an installer.

.DESCRIPTION
The script collects the binaries of a finished build into "peek2.zip" and copies the
installer of the build to "peek2_setup.exe". Both files are written to the output
directory.

.PARAMETER Platform
The platform of the build. Default is 'x64'.

.PARAMETER Configuration
The configuration of the build. Default is 'Release'.

.PARAMETER OutputDirectory
The directory the two files are written to. Default is "artifacts\release".

.PARAMETER Version
Version to include in the published file names, for example 0.2.2. When given,
the files are named peek2_<version>.zip and peek2_setup_<version>.exe. Without
it the legacy names peek2.zip and peek2_setup.exe are used.

.EXAMPLE
.\tools\build\package-release.ps1 -Version 0.2.2
Creates artifacts\release\peek2_0.2.2.zip and artifacts\release\peek2_setup_0.2.2.exe.
#>
param (
    [string]$Platform = 'x64',
    [string]$Configuration = 'Release',
    [string]$OutputDirectory = '',
    [string]$Version = ''
)

$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
$repoRoot = $scriptDir
while ($repoRoot -and -not (Test-Path (Join-Path $repoRoot "PowerToys.slnx"))) {
    $parent = Split-Path -Parent $repoRoot
    if ($parent -eq $repoRoot) {
        Write-Error "Could not find the root of the repository."
        exit 1
    }
    $repoRoot = $parent
}

if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $repoRoot "artifacts\release"
}

# Published assets carry the version so that downloads stay identifiable after
# several releases. Local builds that omit -Version keep the legacy names.
$versionSuffix = if ($Version) { "_$Version" } else { '' }

$buildDirectory = Join-Path $repoRoot "$Platform\$Configuration"
if (-not (Test-Path $buildDirectory)) {
    Write-Error "There is no build in $buildDirectory. Build the program first."
    exit 1
}

New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null

# ---------------------------------------------------------------- portable archive

# The files that are needed to run the program. Everything else - the debug symbols,
# the metadata of the runtime libraries and the intermediate files of the compiler - is
# left out.
$portable = @(
    @{ Source = 'Peek2.exe';        Target = 'Peek2.exe' },
    @{ Source = 'Peek2.ico';        Target = 'Peek2.ico' },
    @{ Source = 'Peek2Update.ico';  Target = 'Peek2Update.ico' },
    @{ Source = 'bin\Peek2.dll';    Target = 'bin\Peek2.dll' },
    @{ Source = 'bin\Peek2.UI.exe'; Target = 'bin\Peek2.UI.exe' }
)

# The WebView2 SDK copies its loader DLL into the output. Include it when
# present; the native code links the static loader, but keeping the DLL makes
# the package robust across SDK versions.
$webview2Loader = Join-Path $buildDirectory 'bin\WebView2Loader.dll'
if (Test-Path $webview2Loader) {
    $portable += @(@{ Source = 'bin\WebView2Loader.dll'; Target = 'bin\WebView2Loader.dll' })
}

$stagingDirectory = Join-Path $env:TEMP ("peek2-package-" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $stagingDirectory | Out-Null

try {
    foreach ($entry in $portable) {
        $source = Join-Path $buildDirectory $entry.Source
        if (-not (Test-Path $source)) {
            Write-Error "The build is incomplete, $source is missing."
            exit 1
        }

        $target = Join-Path $stagingDirectory $entry.Target
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        Copy-Item -Path $source -Destination $target -Force
    }

    $archive = Join-Path $OutputDirectory "peek2$versionSuffix.zip"
    if (Test-Path $archive) {
        Remove-Item $archive -Force
    }

    Compress-Archive -Path (Join-Path $stagingDirectory '*') -DestinationPath $archive -CompressionLevel Optimal
    Write-Host ("[PACKAGE] {0} ({1:N1} MB)" -f $archive, ((Get-Item $archive).Length / 1MB))
}
finally {
    Remove-Item -Path $stagingDirectory -Recurse -Force -ErrorAction SilentlyContinue
}

# --------------------------------------------------------------------- installer

# The installer is built by the WiX bootstrapper. Its name carries the version, so it
# is copied to the published name (with the requested version suffix, if any).
$installerDirectory = Join-Path $repoRoot "installer\Peek2SetupVNext\$Platform\$Configuration"

# Only publish the per-user installer: it installs into the current user's profile and
# does not require administrator privileges. The per-machine package always triggers UAC.
if (-not (Test-Path $installerDirectory)) {
    Write-Error "[PACKAGE] No installer directory found in $installerDirectory."
    exit 1
}

$installers = @(Get-ChildItem -Path $installerDirectory -Recurse -Filter 'Peek2UserSetup-*.exe' -ErrorAction SilentlyContinue)
if ($installers.Count -eq 0) {
    Write-Error "[PACKAGE] No per-user installer (Peek2UserSetup-*.exe) found in $installerDirectory."
    exit 1
}
if ($installers.Count -gt 1) {
    Write-Error "[PACKAGE] Multiple per-user installers found in ${installerDirectory}: $($installers.FullName -join ', ')."
    exit 1
}

$installer = $installers[0]
$target = Join-Path $OutputDirectory "peek2_setup$versionSuffix.exe"
Copy-Item -Path $installer.FullName -Destination $target -Force
Write-Host ("[PACKAGE] {0} ({1:N1} MB)" -f $target, ((Get-Item $target).Length / 1MB))

Write-Host '[PACKAGE] Completed'
