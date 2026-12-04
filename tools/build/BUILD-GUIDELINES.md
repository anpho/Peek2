# Build scripts – quick guideline

Use these scripts to build PowerToys locally. They auto-detect your platform (x64/arm64), initialize the Visual Studio developer environment, and write helpful logs on failure.

## Quick start (from cmd.exe)
- Fast essentials (runner + settings) and NuGet restore first:
  - `tools\build\build-essentials.cmd`
- Build projects in the current folder:
  - `tools\build\build.cmd`

Tip: Add `D:\PowerToys\tools\build` to your PATH to use the wrappers anywhere.

## Fast local iteration

Two environment switches shorten local builds. Neither is used by CI, so merge-gating
builds keep static analysis and vcpkg validation.

| Variable | Effect |
|---|---|
| `PEEK2_FAST_BUILD=1` | Skips MSVC static analysis (`/analyze`) via `SkipCppCodeAnalysis=true`. |
| `PEEK2_SKIP_VCPKG=1` | Skips the vcpkg MSBuild integration via `VcpkgEnabled=false`. |

```powershell
$env:PEEK2_FAST_BUILD = '1'
$env:PEEK2_SKIP_VCPKG = '1'
.\tools\build\build.ps1 -Path .\src\modules\peek\Peek.UI.Native -Platform x64 -Configuration Release
```

Measured on `Peek.UI.Native` (x64 Release, 12 cores):

| Scenario | Time |
|---|---|
| Full rebuild, default | 65.6s |
| Full rebuild, `PEEK2_FAST_BUILD=1` | 48.8s |
| Full rebuild, both switches | 42.0s |
| Incremental, both switches | 9.5s |

`PEEK2_SKIP_VCPKG=1` is only safe once `vcpkg_installed/<platform>` exists. After changing
`vcpkg.json`, or on a clean machine, build without it so the dependencies are reinstalled.

## When to use which
1) `build-essentials.ps1`
   - Restores NuGet for `PowerToys.slnx` and builds essentials (runner, settings).
   - Auto-detects Platform; initializes VS Dev environment automatically.
   - Defaults to `Release`; pass `-Configuration Debug` for a debug build.
   - Pass `-RestoreOnly` to restore without building the projects.
   - Example (PowerShell):
     - `./tools/build/build-essentials.ps1`
     - `./tools/build/build-essentials.ps1 -Platform arm64 -Configuration Release`

2) `build.ps1` (from any folder)
   - Builds any `.sln/.csproj/.vcxproj` in the current directory.
   - Auto-detects Platform; initializes VS Dev environment automatically.
   - For a `.csproj`/`.vcxproj`, passes `/p:SolutionDir=` set to the folder of the solution that lists the project (`PowerToys.slnx`, so the repo/worktree root, for most projects; `installer\` for installer projects), so `$(SolutionDir)`-based `IntDir`/`OutDir` match a solution build. A `/p:SolutionDir=` in the extra args overrides it.
   - Accepts extra MSBuild args (forwarded to msbuild):
     - `./tools/build/build.ps1 '/p:CIBuild=true' '/p:SomeProp=Value'`
   - Restore only:
     - `./tools/build/build.ps1 -RestoreOnly`

3) `build-installer.ps1` (use with caution)
   - Full local packaging pipeline (restore, build, sign MSIX, WiX v5 MSI/bootstrapper).
   - Auto-inits VS Dev environment. Cleans some output (keeps *.exe) under `installer/`.
   - Key options: `-PerUser true|false`, `-InstallerSuffix wix5|vnext`.
   - Example:
     - `./tools/build/build-installer.ps1 -Platform x64 -Configuration Release -PerUser true -InstallerSuffix wix5`

## Logs and troubleshooting
- On failure, see logs in `artifacts\logs\<project>\` at the root of the repo/worktree that contains the project being built (the first parent folder with `PowerToys.slnx`, even when the `tools\build` scripts come from another clone on PATH), where `<project>` is the solution/project file name without its extension:
  - `build.<configuration>.<platform>.all.log` — full text log
  - `build.<configuration>.<platform>.errors.log` — errors only
  - `build.<configuration>.<platform>.warnings.log` — warnings only
  - `build.<configuration>.<platform>.trace.binlog` — open with MSBuild Structured Log Viewer
- VS environment init:
  - Scripts try DevShell first (`Microsoft.VisualStudio.DevShell.dll` / `Enter-VsDevShell`), then fall back to `VsDevCmd.bat`.
  - If VS isn't found, run from "Developer PowerShell for VS 2022" or "Developer PowerShell for VS", or ensure `vswhere.exe` exists under `Program Files (x86)\Microsoft Visual Studio\Installer`.

## Notes
- Override platform explicitly with `-Platform x64|arm64` if needed.
- CMD wrappers: `build.cmd`, `build-essentials.cmd` forward all arguments to the PowerShell scripts.
