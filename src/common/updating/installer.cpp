#include "pch.h"

#include "installer.h"
#include <common/utils/MsiUtils.h>
#include <common/utils/os-detect.h>
#include "utils/winapi_error.h"

#include <common/logger/logger.h>

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <vector>

#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <winver.h>
#include <MsiQuery.h>

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "Msi.lib")

namespace updating
{
    namespace
    {
        // Identity anchors for the Peek2 installer. These are compile-time constants (never read
        // from the attacker-writable UpdateState.json or from the network), so the identity check
        // also holds for fully offline updates. The .exe bootstrapper version resource reports
        // ProductName "Peek2 <arch>" and CompanyName "anpho"; the .msi UpgradeCodes are shared
        // with MsiUtils.h.
        constexpr const wchar_t* PEEK2_PUBLISHER_ORGANIZATION_NAME = L"anpho";
        // NOTE: This must match the WiX bundle Name ("Peek2 $(var.Peek2Platform)", see
        // installer/Peek2SetupVNext/Peek2.wxs). It is intentionally a prefix so the trailing
        // architecture varies. If the product is ever renamed, this constant MUST be updated in
        // lockstep, otherwise a legitimate installer would be rejected here.
        constexpr const wchar_t* PEEK2_PRODUCT_NAME_PREFIX = L"Peek2";
        // Release asset name prefix, kept in sync with updating::INSTALLER_FILENAME_PATTERN.
        constexpr const wchar_t* PEEK2_INSTALLER_FILENAME_PREFIX = L"peek2_setup";

        // Peek2 releases are currently published UNSIGNED: there is no code-signing certificate in
        // the release pipeline (see .github/workflows/release.yml, which has no signtool step), and
        // the shipped setup bootstrapper verifies as "NotSigned". Demanding an Authenticode
        // signature today would therefore reject every legitimate update.
        //
        // The trust anchor is consequently the *identity* of the binary (version resource +
        // UpgradeCode + asset name), which is still a compile-time constant an attacker cannot
        // influence. A signature, when one is present, is always enforced on top of that: a broken
        // or foreign signature is a hard failure. Flip this flag to true in the same change that
        // starts signing releases, and a missing signature becomes a hard failure as well.
        constexpr bool PEEK2_REQUIRE_AUTHENTICODE_SIGNATURE = false;

        // Reads the signer leaf certificate's Organization (O) from the ALREADY-VERIFIED
        // WinVerifyTrust state and returns true only when it is the Peek2 publisher ("anpho").
        // Reading from the verified provider data (instead of re-opening the file by path with
        // CryptQueryObject) binds the publisher check to exactly the signature that was validated
        // against the locked handle, so the file is never read a second time by path.
        bool verified_signer_is_peek2_publisher(CRYPT_PROVIDER_DATA* provData)
        {
            CRYPT_PROVIDER_SGNR* signer = WTHelperGetProvSignerFromChain(provData, 0, FALSE, 0);
            if (!signer || signer->csCertChain == 0)
            {
                return false;
            }

            CRYPT_PROVIDER_CERT* leaf = WTHelperGetProvCertFromChain(signer, 0);
            if (!leaf || !leaf->pCert)
            {
                return false;
            }

            // Match on the certificate's Organization (O) rather than the CN (which can vary,
            // e.g. ".NET"). Compare case-insensitively so a cosmetic casing difference can't cause
            // a false negative. Mutable copies of the OID strings: CertGetNameStringW takes a
            // non-const void* type param.
            //
            // O is tried first; CN is only a fallback for a certificate that carries no O at all
            // (some self-signed code-signing certificates are CN-only). Without the fallback such a
            // certificate would be rejected here and a legitimate update would fail closed.
            for (const char* oid : { static_cast<const char*>(szOID_ORGANIZATION_NAME), static_cast<const char*>(szOID_COMMON_NAME) })
            {
                char attributeOid[64];
                strcpy_s(attributeOid, oid);

                const DWORD nameLen = CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0, attributeOid, nullptr, 0);
                if (nameLen <= 1)
                {
                    continue; // attribute absent; try the next one
                }

                std::wstring value(nameLen, L'\0');
                CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0, attributeOid, value.data(), nameLen);
                value.resize(nameLen - 1); // drop the trailing null terminator

                if (_wcsicmp(value.c_str(), PEEK2_PUBLISHER_ORGANIZATION_NAME) == 0)
                {
                    return true;
                }
            }

            return false;
        }

        // Cached-only whole-chain revocation, evaluated against the same locked handle. Returns
        // true ONLY when a certificate in the chain is DEFINITIVELY revoked per locally cached
        // revocation data. WTD_CACHE_ONLY_URL_RETRIEVAL keeps this off the network; when revocation
        // info isn't cached the result is "offline/unknown", which is deliberately treated as NOT
        // revoked so a legitimate offline update is never rejected just because a CRL wasn't cached
        // (fail-open on unknown, fail-closed only on a real revocation).
        bool cached_revocation_says_revoked(const std::wstring& installerPath, void* verifiedFileHandle)
        {
            WINTRUST_FILE_INFO fileInfo{};
            fileInfo.cbStruct = sizeof(fileInfo);
            fileInfo.pcwszFilePath = installerPath.c_str();
            fileInfo.hFile = verifiedFileHandle;

            GUID actionGuid = WINTRUST_ACTION_GENERIC_VERIFY_V2;

            WINTRUST_DATA trustData{};
            trustData.cbStruct = sizeof(trustData);
            trustData.dwUIChoice = WTD_UI_NONE;
            trustData.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
            trustData.dwUnionChoice = WTD_CHOICE_FILE;
            trustData.dwStateAction = WTD_STATEACTION_VERIFY;
            trustData.dwProvFlags = WTD_SAFER_FLAG | WTD_CACHE_ONLY_URL_RETRIEVAL;
            trustData.pFile = &fileInfo;

            const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &actionGuid, &trustData);

            trustData.dwStateAction = WTD_STATEACTION_CLOSE;
            WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &actionGuid, &trustData);

            return status == static_cast<LONG>(CERT_E_REVOKED);
        }

        std::wstring read_version_string(const std::vector<BYTE>& versionInfo, WORD language, WORD codePage, const wchar_t* name)
        {
            wchar_t subBlock[128];
            swprintf_s(subBlock, L"\\StringFileInfo\\%04x%04x\\%s", language, codePage, name);

            LPVOID value = nullptr;
            UINT valueLen = 0;
            if (VerQueryValueW(versionInfo.data(), subBlock, &value, &valueLen) && value != nullptr && valueLen > 0)
            {
                std::wstring result{ static_cast<const wchar_t*>(value), valueLen };
                result.resize(wcslen(result.c_str()));
                return result;
            }
            return {};
        }

        // .exe (WiX bootstrapper) identity: version resource CompanyName must be "anpho" and
        // ProductName must start with "Peek2".
        bool exe_version_info_is_peek2(const std::wstring& installerPath)
        {
            DWORD ignoredHandle = 0;
            const DWORD size = GetFileVersionInfoSizeW(installerPath.c_str(), &ignoredHandle);
            if (size == 0)
            {
                Logger::error(L"Installer '{}' has no version resource (error {:#x})", installerPath, GetLastError());
                return false;
            }

            std::vector<BYTE> versionInfo(size);
            if (!GetFileVersionInfoW(installerPath.c_str(), 0, size, versionInfo.data()))
            {
                Logger::error(L"Couldn't read the version resource of installer '{}' (error {:#x})", installerPath, GetLastError());
                return false;
            }

            struct LangAndCodePage
            {
                WORD language;
                WORD codePage;
            };
            LangAndCodePage* translations = nullptr;
            UINT translationsBytes = 0;
            if (!VerQueryValueW(versionInfo.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&translations), &translationsBytes) ||
                translations == nullptr || translationsBytes < sizeof(LangAndCodePage))
            {
                Logger::error(L"Installer '{}' version resource has no translation table", installerPath);
                return false;
            }

            const size_t translationCount = translationsBytes / sizeof(LangAndCodePage);
            for (size_t i = 0; i < translationCount; ++i)
            {
                const std::wstring company = read_version_string(versionInfo, translations[i].language, translations[i].codePage, L"CompanyName");
                const std::wstring product = read_version_string(versionInfo, translations[i].language, translations[i].codePage, L"ProductName");

                if (_wcsicmp(company.c_str(), PEEK2_PUBLISHER_ORGANIZATION_NAME) == 0 &&
                    product.starts_with(PEEK2_PRODUCT_NAME_PREFIX))
                {
                    return true;
                }
            }

            Logger::error(L"Installer '{}' version resource doesn't match the Peek2 bootstrapper identity", installerPath);
            return false;
        }

        // .msi identity: the package UpgradeCode (read read-only from the MSI database, so no
        // custom actions run) must be one of Peek2's UpgradeCodes (shared with MsiUtils.h).
        bool msi_upgrade_code_is_peek2(const std::wstring& installerPath)
        {
            PMSIHANDLE database;
            UINT result = MsiOpenDatabaseW(installerPath.c_str(), MSIDBOPEN_READONLY, &database);
            if (result != ERROR_SUCCESS)
            {
                Logger::error(L"Couldn't open installer '{}' as an MSI database (error {})", installerPath, result);
                return false;
            }

            PMSIHANDLE view;
            result = MsiDatabaseOpenViewW(database, L"SELECT `Value` FROM `Property` WHERE `Property` = 'UpgradeCode'", &view);
            if (result != ERROR_SUCCESS)
            {
                Logger::error(L"Couldn't query the UpgradeCode of MSI '{}' (error {})", installerPath, result);
                return false;
            }

            result = MsiViewExecute(view, 0);
            if (result != ERROR_SUCCESS)
            {
                Logger::error(L"Couldn't execute the UpgradeCode query for MSI '{}' (error {})", installerPath, result);
                return false;
            }

            PMSIHANDLE record;
            result = MsiViewFetch(view, &record);
            if (result != ERROR_SUCCESS)
            {
                Logger::error(L"MSI '{}' has no UpgradeCode property (error {})", installerPath, result);
                return false;
            }

            wchar_t upgradeCode[64] = {};
            DWORD upgradeCodeLen = ARRAYSIZE(upgradeCode);
            result = MsiRecordGetStringW(record, 1, upgradeCode, &upgradeCodeLen);
            if (result != ERROR_SUCCESS)
            {
                Logger::error(L"Couldn't read the UpgradeCode value of MSI '{}' (error {})", installerPath, result);
                return false;
            }

            if (_wcsicmp(upgradeCode, PEEK2_UPGRADE_CODE) == 0 ||
                _wcsicmp(upgradeCode, PEEK2_UPGRADE_CODE_USER) == 0)
            {
                return true;
            }

            Logger::error(L"MSI '{}' UpgradeCode {} is not a known Peek2 package", installerPath, upgradeCode);
            return false;
        }

        // The release asset must still be named like the Peek2 setup bootstrapper. This is the
        // cheapest of the three anchors and is what the download path itself keys on, so a
        // same-identity binary dropped under a different name is still rejected.
        bool filename_is_peek2_setup(const std::wstring& installerPath)
        {
            std::wstring filename = std::filesystem::path(installerPath).filename().wstring();
            std::transform(filename.begin(), filename.end(), filename.begin(), ::towlower);
            if (filename.starts_with(PEEK2_INSTALLER_FILENAME_PREFIX))
            {
                return true;
            }

            Logger::error(L"Installer '{}' is not named like a Peek2 setup bootstrapper", installerPath);
            return false;
        }

        // Confirms the installer is *the Peek2 installer*, not merely *some* signed or unsigned
        // binary. Without this, an attacker who can drop any executable into the user-writable
        // updates folder could have it launched by the updater (a confused-deputy execution).
        bool is_expected_peek2_installer(const std::wstring& installerPath)
        {
            if (!filename_is_peek2_setup(installerPath))
            {
                return false;
            }
            if (installerPath.ends_with(L".msi"))
            {
                return msi_upgrade_code_is_peek2(installerPath);
            }
            // Otherwise it is the WiX bootstrapper .exe (matching how the update is launched).
            return exe_version_info_is_peek2(installerPath);
        }
    }

    bool verify_installer_trust(const std::wstring& installerPath, void* verifiedFileHandle)
    {
        WINTRUST_FILE_INFO fileInfo{};
        fileInfo.cbStruct = sizeof(fileInfo);
        fileInfo.pcwszFilePath = installerPath.c_str();
        fileInfo.hFile = verifiedFileHandle; // verify the exact bytes we hold open, closing the TOCTOU window
        fileInfo.pgKnownSubject = nullptr;

        GUID actionGuid = WINTRUST_ACTION_GENERIC_VERIFY_V2;

        WINTRUST_DATA trustData{};
        trustData.cbStruct = sizeof(trustData);
        trustData.dwUIChoice = WTD_UI_NONE;
        trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
        trustData.dwUnionChoice = WTD_CHOICE_FILE;
        trustData.dwStateAction = WTD_STATEACTION_VERIFY;
        // WTD_CACHE_ONLY_URL_RETRIEVAL keeps chain building local: without it WinVerifyTrust can
        // reach the network to fetch missing intermediates, which may hang or time out when the
        // update is applied offline. Revocation checks are already disabled above for the same reason.
        trustData.dwProvFlags = WTD_SAFER_FLAG | WTD_CACHE_ONLY_URL_RETRIEVAL;
        trustData.pFile = &fileInfo;

        const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &actionGuid, &trustData);

        // Read the signer from the verified state BEFORE closing it, so the publisher check is
        // bound to exactly the signature just validated against the locked handle.
        bool signerIsPublisher = false;
        if (status == ERROR_SUCCESS)
        {
            if (CRYPT_PROVIDER_DATA* provData = WTHelperProvDataFromStateData(trustData.hWVTStateData))
            {
                signerIsPublisher = verified_signer_is_peek2_publisher(provData);
            }
        }

        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &actionGuid, &trustData);

        // Three outcomes, because "no signature" and "bad signature" carry opposite meanings:
        // a Peek2 release is legitimately unsigned today, but a present-and-broken signature is
        // always the tamper signal.
        const bool signed_ok = status == ERROR_SUCCESS;
        const bool unsigned_file = status == TRUST_E_NOSIGNATURE ||
                                   status == TRUST_E_SUBJECT_FORM_UNKNOWN ||
                                   status == TRUST_E_PROVIDER_UNKNOWN;

        if (!signed_ok && !unsigned_file)
        {
            Logger::error(L"Installer Authenticode trust verification failed for '{}' (status: {:#010x})", installerPath, static_cast<uint32_t>(status));
            return false;
        }

        if (signed_ok && !signerIsPublisher)
        {
            // Reaches here both when the signer's organization is not "anpho" and when the signer
            // information couldn't be read from the verified state at all; the wording covers both
            // so it isn't misread as "a specific, known foreign signer".
            Logger::error(L"Installer '{}' is Authenticode-signed but its signer could not be confirmed as the Peek2 publisher; refusing to run it", installerPath);
            return false;
        }

        if (unsigned_file)
        {
            if (PEEK2_REQUIRE_AUTHENTICODE_SIGNATURE)
            {
                Logger::error(L"Installer '{}' is not Authenticode-signed, which this build requires; refusing to run it", installerPath);
                return false;
            }
            // Accepted by policy (Peek2 releases are unsigned), but only together with the identity
            // pinning below: the signature cannot vouch for the binary, so its identity must.
            Logger::warn(L"Installer '{}' is not Authenticode-signed; relying on identity pinning instead", installerPath);
        }

        if (signed_ok)
        {
            // Reject only a chain that is DEFINITIVELY revoked per locally cached revocation data;
            // offline/unknown is treated as not-revoked so offline updates still succeed.
            if (cached_revocation_says_revoked(installerPath, verifiedFileHandle))
            {
                Logger::error(L"Installer '{}' certificate chain is revoked; refusing to run it", installerPath);
                return false;
            }
        }

        // Identity pinning is mandatory on every path: it is the only anchor available for an
        // unsigned release, and it stops a differently-named or differently-built binary from being
        // launched by the updater even when it carries a valid signature.
        if (!is_expected_peek2_installer(installerPath))
        {
            Logger::error(L"Installer '{}' is not the Peek2 installer; refusing to run it", installerPath);
            return false;
        }

        return true;
    }
}
