#pragma once

#include <string>
#include <optional>

#include <winrt/Windows.Foundation.h>
#include <common/version/helper.h>

namespace updating
{
    // Verifies that the installer at installerPath is the Peek2 installer and is safe to run.
    //
    // The downloaded installer lives in a user-writable directory
    // (%LOCALAPPDATA%\anpho\Peek2\Updates), so a local attacker could swap it before it is
    // launched (TOCTOU). This check must therefore run immediately before launching it.
    //
    // Trust policy, in order:
    //   1. A signature, when present, must verify (chain to a trusted root) and its signer's
    //      organization must be the Peek2 publisher. A present-but-broken or foreign signature is
    //      always rejected: it is the tamper signal.
    //   2. Peek2 releases are currently unsigned (no code-signing certificate in the release
    //      pipeline), so a missing signature is accepted by policy. Setting
    //      PEEK2_REQUIRE_AUTHENTICODE_SIGNATURE in installer.cpp turns that into a hard failure
    //      once releases start being signed.
    //   3. Identity pinning is mandatory on every path: the file name must match the release asset
    //      pattern, and the .exe version resource (CompanyName "anpho", ProductName "Peek2 <arch>")
    //      or the .msi UpgradeCode must match Peek2's compile-time constants.
    //
    // verifiedFileHandle, when non-null, must be a HANDLE opened with sharing that denies
    // write/delete to other processes; it is passed to WinVerifyTrust so the exact bytes that
    // were verified are the bytes that get executed, fully closing the time-of-check /
    // time-of-use window.
    bool verify_installer_trust(const std::wstring& installerPath, void* verifiedFileHandle = nullptr);
}
