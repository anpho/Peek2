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

.EXAMPLE
.\tools\build\package-release.ps1
Creates artifacts\release\peek2.zip and artifacts\release\peek2_setup.exe from the x64 Release build.
#>
param (
    [string]$Platform = 'x64',
    [string]$Configuration = 'Release',
    [string]$OutputDirectory = ''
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
$portable = @{
    'Peek2.exe'                = 'Peek2.exe'
    'PowerToys.Interop.dll'    = 'PowerToys.Interop.dll'
    'PowerToys.GPOWrapper.dll' = 'PowerToys.GPOWrapper.dll'
    'svgs'                     = 'svgs'
    'WinUI3Apps'               = 'WinUI3Apps'
}

$stagingDirectory = Join-Path $env:TEMP ("peek2-package-" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $stagingDirectory | Out-Null

try {
    foreach ($entry in $portable.GetEnumerator()) {
        $source = Join-Path $buildDirectory $entry.Value
        if (-not (Test-Path $source)) {
            Write-Error "The build is incomplete, $source is missing."
            exit 1
        }

        Copy-Item -Path $source -Destination (Join-Path $stagingDirectory $entry.Key) -Recurse -Force
    }

    # The symbols and the files of the compiler are not needed to run the program.
    $unneeded = Get-ChildItem -Path $stagingDirectory -Recurse -File |
        Where-Object { $_.Extension -in '.pdb', '.lastcodeanalysissucceeded', '.winmd' }
    foreach ($file in $unneeded) {
        Remove-Item -LiteralPath $file.FullName -Force -ErrorAction SilentlyContinue
    }

    $archive = Join-Path $OutputDirectory 'peek2.zip'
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
# is renamed to the name that is published.
$installerDirectory = Join-Path $repoRoot "installer\Peek2SetupVNext\$Platform\$Configuration"
$installer = $null
if (Test-Path $installerDirectory) {
    $installer = Get-ChildItem -Path $installerDirectory -Recurse -Filter '*.exe' -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -like 'Peek2*Setup*' } |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
}

if ($installer) {
    $target = Join-Path $OutputDirectory 'peek2_setup.exe'
    Copy-Item -Path $installer.FullName -Destination $target -Force
    Write-Host ("[PACKAGE] {0} ({1:N1} MB)" -f $target, ((Get-Item $target).Length / 1MB))
}
else {
    Write-Warning "[PACKAGE] No installer found in $installerDirectory. Only the archive was created."
}

Write-Host '[PACKAGE] Completed'
