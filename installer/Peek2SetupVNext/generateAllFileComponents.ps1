[CmdletBinding()]
Param(
    [Parameter(Mandatory = $True, Position = 1)]
    [string]$platform,
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$originalWxs = @{}
trap {
    foreach ($path in $originalWxs.Keys) {
        [IO.File]::WriteAllBytes($path, $originalWxs[$path])
    }
    throw $_
}

. "$PSScriptRoot\InstallerMedia.ps1"
$fileListRoots = @{}
$installerFiles = [Collections.Generic.List[object]]::new()

Function Generate-FileList() {
    [CmdletBinding()]
    Param(
        # Retained for call-site compatibility; the build no longer reads .deps.json manifests.
        [Parameter(Mandatory = $True, Position = 1)]
        [AllowEmptyString()]
        [string]$fileDepsJson,
        [Parameter(Mandatory = $True, Position = 2)]
        [string]$fileListName,
        [Parameter(Mandatory = $True, Position = 3)]
        [string]$wxsFilePath,
        # Directory that contains the files to harvest.
        [Parameter(Mandatory = $False, Position = 4)]
        [string]$depsPath,
        # Retained for call-site compatibility; launcher plugins are no longer part of the product.
        [Parameter(Mandatory = $False, Position = 5)]
        [bool]$isLauncherPlugin,
        # Optional per-list override of the harvested file patterns.
        [Parameter(Mandatory = $False, Position = 6)]
        [string[]]$includeList
    )

    $fileWxs = Get-Content $wxsFilePath;

    $fileExclusionList = @("*.pdb", "*.lastcodeanalysissucceeded", "createdump.exe", "peek2.exe", "PowerToys.Interop.dll", "PowerToys.Interop.winmd", "PowerToys.GPOWrapper.dll", "PowerToys.GPOWrapper.winmd")

    if ($null -ne $includeList -and $includeList.Count -gt 0) {
        $fileInclusionList = $includeList
    } else {
        # Native output only: binaries, WinRT metadata, and self-contained resource files.
        $fileInclusionList = @("*.dll", "*.exe", "*.winmd", "*.json", "*.png", "*.ico", "*.svg", "*.pri")
    }

    $fileList = Get-ChildItem -Path (Join-Path $depsPath '*') -Include $fileInclusionList -Exclude $fileExclusionList -File -Name
    $fileListRoots[$fileListName] = $depsPath

    $fileWxs = $fileWxs -replace "<\?define $([regex]::Escape($fileListName))=.*?\?>", "<?define $fileListName=$($fileList -join ';')?>"

    Set-Content -Path $wxsFilePath -Value $fileWxs
}

Function Generate-FileComponents() {
    [CmdletBinding()]
    Param(
        [Parameter(Mandatory = $True, Position = 1)]
        [string]$fileListName,
        [Parameter(Mandatory = $True, Position = 2)]
        [string]$wxsFilePath
    )

    $wxsFile = Get-Content $wxsFilePath;

    $wxsFile | ForEach-Object {
        if ($_ -match "(<?define $fileListName=)(.*)\?>") {
            [Diagnostics.CodeAnalysis.SuppressMessageAttribute('PSUseDeclaredVarsMoreThanAssignments', 'fileList',
            Justification = 'variable is used in another scope')]

            $fileList = $matches[2] -split ';' | Where-Object { $_ -ne '' }
            return
        }
    }

    if ($null -eq $fileList -or $fileList.Count -eq 0) {
        # No files to generate components for — leave placeholder intact
        return
    }

    $componentId = "$($fileListName)_Component"

    $componentDefs = "`r`n"
    $componentDefs +=
    @"
            <Component Id="$($componentId)" Guid="$([guid]::NewGuid().ToString().ToUpperInvariant())">
              <RegistryKey Root="`$(var.RegistryScope)" Key="Software\Classes\peek2\components">
                <RegistryValue Type="string" Name="$($componentId)" Value="" KeyPath="yes"/>
              </RegistryKey>`r`n
"@

    foreach ($file in $fileList) {
        $fileTmp = $file -replace "-", "_"
        $fileTmp = $fileTmp -replace "[^A-Za-z0-9_.]", "_"
        if ($fileTmp -match "^[^A-Za-z_]") { $fileTmp = "_$fileTmp" }
        $installerFiles.Add([pscustomobject]@{
            Id = "$($fileListName)_File_$($fileTmp)"
            Component = $componentId
            SourcePath = Join-Path $fileListRoots[$fileListName] $file
            WxsPath = $wxsFilePath
        })
        $componentDefs +=
    @"
              <File Id="$($fileListName)_File_$($fileTmp)" Source="`$(var.$($fileListName)Path)\$($file)" />`r`n
"@
    }

    $componentDefs +=
    @"
            </Component>`r`n
"@

    $wxsFile = $wxsFile -replace "\s+(<!--$($fileListName)_Component_Def-->)", $componentDefs

    $componentRef =
    @"
            <ComponentRef Id="$($componentId)" />
"@

    $wxsFile = $wxsFile -replace "\s+(</ComponentGroup>)", "$componentRef`r`n    </ComponentGroup>"

    Set-Content -Path $wxsFilePath -Value $wxsFile
}

# A failed harvest never reaches the MSI post-build template restore.
foreach ($file in (Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.wxs' -File)) {
    $originalWxs[$file.FullName] = [IO.File]::ReadAllBytes($file.FullName)
}

if ($platform -ceq "arm64") {
    $platform = "ARM64"
}

# Root output (x64\<Configuration>): native support DLLs and metadata. The runner (Peek2.exe) is installed explicitly by Core.wxs and excluded here.
# Obsolete upstream artifacts are excluded even if a stale build output directory still contains them.
Generate-FileList -fileDepsJson "" -fileListName BaseApplicationsFiles -wxsFilePath $PSScriptRoot\BaseApplications.wxs -depsPath "$PSScriptRoot\..\..\$platform\$Configuration"
Generate-FileComponents -fileListName "BaseApplicationsFiles" -wxsFilePath $PSScriptRoot\BaseApplications.wxs

# WinUI3Apps output: the native Peek module (PowerToys.Peek.dll) and Peek UI executable
# (PowerToys.Peek.UI.exe). The runner loads the module from WinUI3Apps/PowerToys.Peek.dll and the
# module launches WinUI3Apps/PowerToys.Peek.UI.exe, so both stay in that folder.
Generate-FileList -fileDepsJson "" -fileListName PeekFiles -wxsFilePath $PSScriptRoot\Peek.wxs -depsPath "$PSScriptRoot\..\..\$platform\$Configuration\WinUI3Apps" -includeList @("*.dll", "*.exe")
Generate-FileComponents -fileListName "PeekFiles" -wxsFilePath $PSScriptRoot\Peek.wxs

# Peek assets (WinUI3Apps\Assets\Peek\Icon.ico).
Generate-FileList -fileDepsJson "" -fileListName PeekAssetsFiles -wxsFilePath $PSScriptRoot\Peek.wxs -depsPath "$PSScriptRoot\..\..\$platform\$Configuration\WinUI3Apps\Assets\Peek\"
Generate-FileComponents -fileListName "PeekAssetsFiles" -wxsFilePath $PSScriptRoot\Peek.wxs

Set-InstallerMedia -Files $installerFiles.ToArray() -ProductWxsPath "$PSScriptRoot\Product.wxs" -ManifestPath "$PSScriptRoot\obj\InstallerMedia.json"
