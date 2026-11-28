setlocal enableDelayedExpansion

IF NOT DEFINED PTRoot (SET PTRoot=..\..)

SET PlatformArg=%~1
IF NOT DEFINED PlatformArg (SET PlatformArg=x64)
IF /I "%PlatformArg%"=="ARM64" SET PlatformArg=arm64
IF /I "%PlatformArg%"=="x64" SET PlatformArg=x64
SET VCToolsVersion=!VCToolsVersion!
SET ClearDevCommandPromptEnvVars=false

rem Peek-only build: Peek.UI is built into the WinUI3Apps output by the normal solution
rem build, so no extra per-module Publish step is needed here.
