"""Moves the registry area of the program out of the one of the upstream.

The upstream PowerToys writes its settings into the registry of Microsoft and
into the folder Microsoft of the local application data. A program that is
installed next to it must not use the same places, so every key of this
project now lives under anpho.

The script changes the files of the project and checks that every change was
made, so that a file that was moved does not slip through.
"""

import os
import sys
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# The identifier of the trace provider is written into the registry of the
# event tracing, so it needs its own one to not overwrite the one of the
# upstream.
PROVIDER_GUID = str(uuid.uuid4()).upper()
# The macro of the tracing takes the parts of the identifier the way they are
# written in the text of the identifier.
PROVIDER_BYTES = ("(0x{}".format(PROVIDER_GUID[0:8].lower())
                  + ", 0x{}".format(PROVIDER_GUID[9:13].lower())
                  + ", 0x{}".format(PROVIDER_GUID[14:18].lower())
                  + ", " + ", ".join("0x{}".format(PROVIDER_GUID[19:23].lower()[i:i + 2])
                                     for i in range(0, 8, 2))
                  + ", " + ", ".join("0x{}".format(PROVIDER_GUID[24:36].lower()[i:i + 2])
                                     for i in range(0, 12, 2))
                  + ")")
PROVIDER_GUID_BRACED = "{" + PROVIDER_GUID + "}"


def read(path):
    with open(os.path.join(ROOT, path), "r", encoding="utf-8-sig", newline="") as handle:
        return handle.read()


def write(path, text):
    with open(os.path.join(ROOT, path), "w", encoding="utf-8-sig", newline="") as handle:
        handle.write(text)


def sub(path, pairs):
    """Replaces the texts of a file and checks that every one was found."""
    text = read(path)
    for old, new in pairs:
        if old not in text:
            print(f"  MISSING in {path}: {old[:70]}")
            sys.exit(1)
        text = text.replace(old, new)
    write(path, text)
    print(f"  {path}: {len(pairs)} 处")


def main():
    print("changing the registry area of the program")

    # The registry of the program and the folder of the settings.
    sub("src/common/interop/shared_constants.h", [
        (r'const wchar_t APPDATA_PATH[] = L"Microsoft\\PowerToys";',
         r'const wchar_t APPDATA_PATH[] = L"anpho\\Peek2";'),
    ])

    sub("src/common/SettingsAPI/settings_helpers.cpp", [
        (r'DataDiagnosticsRegKey = L"Software\\Classes\\PowerToys"',
         r'DataDiagnosticsRegKey = L"Software\\anpho\\Peek2"'),
        (r'result += L"\\Microsoft\\PowerToys";', r'result += L"\\anpho\\Peek2";'),
    ])

    sub("src/common/Telemetry/TraceBase.h", [
        (r'DataDiagnosticsRegKey = L"Software\\Classes\\PowerToys"',
         r'DataDiagnosticsRegKey = L"Software\\anpho\\Peek2"'),
    ])

    sub("src/common/Telemetry/EtwTrace/EtwTrace.cpp", [
        (r'DataDiagnosticsRegKey = L"Software\\Classes\\PowerToys"',
         r'DataDiagnosticsRegKey = L"Software\\anpho\\Peek2"'),
        (r'result += L"\\Microsoft\\PowerToys";', r'result += L"\\anpho\\Peek2";'),
    ])

    # The identifier of the trace provider.
    sub("src/common/Telemetry/EtwTrace/EtwTrace.h", [
        (r'PowerToysProviderGUID = L"{38e8889b-9731-53f5-e901-e8a7c1753074}"',
         f'Peek2ProviderGUID = L"{PROVIDER_GUID_BRACED}"'),
    ])
    sub("src/common/Telemetry/EtwTrace/EtwTrace.cpp", [
        ("PowerToysProviderGUID", "Peek2ProviderGUID"),
    ])

    for path in ("src/modules/peek/peek/trace.cpp", "src/runner/trace.cpp",
                 "installer/Peek2SetupCustomActionsVNext/CustomAction.cpp"):
        old_bytes = ("(0x38e8889b, 0x9731, 0x53f5, 0xe9, 0x01, 0xe8, 0xa7, 0xc1, 0x75, 0x30, 0x74)")
        sub(path, [
            ('"Microsoft.PowerToys"', '"anpho.Peek2"'),
            (f"// {{38e8889b-9731-53f5-e901-e8a7c1753074}}", f"// {PROVIDER_GUID_BRACED}"),
            (old_bytes, PROVIDER_BYTES),
        ])

    # The scheme of the links that the notifications use.
    sub("src/runner/main.cpp", [
        (r'PT_URI_PROTOCOL_SCHEME[] = L"powertoys://"', r'PT_URI_PROTOCOL_SCHEME[] = L"peek2://"'),
        (r'VIDEO_CONFERENCE_CLEANUP_MARKER_KEY[] = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\PowerToys"',
         r'VIDEO_CONFERENCE_CLEANUP_MARKER_KEY[] = L"Software\\Classes\\Local Settings\\Software\\anpho\\Peek2"'),
    ])

    sub("src/runner/UpdateUtils.cpp", [
        (r'L"powertoys://update_now/"', r'L"peek2://update_now/"'),
        (r'L"powertoys://open_overview/"', r'L"peek2://open_overview/"'),
    ])

    sub("src/common/notifications/NotificationUtil.cpp", [
        (r'L"powertoys://cant_drag_elevated_disable/"', r'L"peek2://cant_drag_elevated_disable/"'),
    ])

    # The identity of the program, used by the notifications and the shortcut.
    sub("src/common/notifications/notifications.cpp", [
        (r'APPLICATION_ID = L"Microsoft.PowerToysWin32"', r'APPLICATION_ID = L"anpho.Peek2"'),
    ])

    # The rules of the group policy.
    sub("src/common/utils/gpo.h", [
        (r'POLICIES_PATH = L"SOFTWARE\\Policies\\PowerToys"',
         r'POLICIES_PATH = L"SOFTWARE\\Policies\\anpho\\Peek2"'),
    ])

    # The place where the installer writes the scope of the installation.
    sub("src/common/utils/registry.h", [
        (r'INSTALL_SCOPE_REG_KEY[] = L"Software\\Classes\\powertoys\\"',
         r'INSTALL_SCOPE_REG_KEY[] = L"Software\\Classes\\peek2\\"'),
    ])

    # The name of the value that starts the program with the system.
    sub("src/modules/peek/Peek.UI.Native/AutoStart.h", [
        (r'kValueName[] = L"PowerToys.Peek"', r'kValueName[] = L"anpho.Peek2"'),
    ])

    # The folder of the settings of the preview.
    sub("src/modules/peek/Peek.UI.Native/Settings/PeekSettings.cpp", [
        (r'path += L"\\Microsoft\\PowerToys\\Peek";', r'path += L"\\anpho\\Peek2";'),
    ])

    # The comments that name the places.
    sub("src/common/utils/shell_ext_registration.h", [
        (r'Software\\Microsoft\\PowerToys\\ModuleName', r'Software\\anpho\\Peek2\\ModuleName'),
    ])
    sub("src/modules/peek/Peek.UI.Native/SettingsWindow.h", [
        (r'%LOCALAPPDATA%\Microsoft\PowerToys\Peek\settings.json',
         r'%LOCALAPPDATA%\anpho\Peek2\settings.json'),
    ])
    sub("src/common/updating/installer.h", [
        (r'(%LOCALAPPDATA%\Microsoft\PowerToys\Updates)',
         r'(%LOCALAPPDATA%\anpho\Peek2\Updates)'),
    ])

    print("changing the installer")
    sub("installer/Peek2SetupVNext/Core.wxs", [
        (r'Key="Software\Classes\powertoys"', r'Key="Software\Classes\peek2"'),
        (r'Key="Software\Classes\powertoys\components"', r'Key="Software\Classes\peek2\components"'),
        (r'Key="Software\Microsoft\PowerToys"', r'Key="Software\anpho\Peek2"'),
        (r'Value="Microsoft.PowerToysWin32"', r'Value="anpho.Peek2"'),
        (r'Id="powertoys_per_machine_comp"', r'Id="peek2_per_machine_comp"'),
        (r'Id="powertoys_env_path_user"', r'Id="peek2_env_path_user"'),
        (r'Id="powertoys_env_path_machine"', r'Id="peek2_env_path_machine"'),
        (r'Id="powertoys_toast_clsid"', r'Id="peek2_toast_clsid"'),
        (r'Id="Remove_powertoys_toast_clsid"', r'Id="Remove_peek2_toast_clsid"'),
        (r'Id="powertoys_exe"', r'Id="peek2_exe"'),
        (r'Name="powertoys_env_path_user"', r'Name="peek2_env_path_user"'),
        (r'Name="powertoys_env_path_machine"', r'Name="peek2_env_path_machine"'),
    ])

    sub("installer/Peek2SetupVNext/Peek.wxs", [
        (r'Key="Software\Classes\powertoys\components"', r'Key="Software\Classes\peek2\components"'),
    ])
    sub("installer/Peek2SetupVNext/Tools.wxs", [
        (r'Key="Software\Classes\powertoys\components"', r'Key="Software\Classes\peek2\components"'),
    ])
    sub("installer/Peek2SetupVNext/generateAllFileComponents.ps1", [
        (r'Key="Software\Classes\powertoys\components"', r'Key="Software\Classes\peek2\components"'),
    ])
    sub("installer/Peek2SetupCustomActionsVNext/CustomAction.cpp", [
        (r'DataDiagnosticsRegKey = L"Software\\Classes\\PowerToys"',
         r'DataDiagnosticsRegKey = L"Software\\anpho\\Peek2"'),
    ])

    print(f"\nthe trace provider of the program is {PROVIDER_GUID_BRACED}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
