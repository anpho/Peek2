#include "pch.h"
#include "FileInfoTip.h"
#include "Localization.h"

#include <propkey.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>

#include <algorithm>
#include <array>
#include <vector>

namespace
{
    std::wstring FormatBytes(unsigned long long bytes)
    {
        const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
        double value = static_cast<double>(bytes);
        size_t unit = 0;
        while (value >= 1024.0 && unit + 1 < std::size(units))
        {
            value /= 1024.0;
            ++unit;
        }

        wchar_t buffer[64]{};
        swprintf_s(buffer, L"%.1f %s", value, units[unit]);
        return buffer;
    }

    std::wstring FormatFileTime(const FILETIME& file_time)
    {
        FILETIME local{};
        if (!FileTimeToLocalFileTime(&file_time, &local))
        {
            return {};
        }

        SYSTEMTIME system_time{};
        if (!FileTimeToSystemTime(&local, &system_time))
        {
            return {};
        }

        wchar_t buffer[64]{};
        swprintf_s(buffer,
                   L"%04u-%02u-%02u %02u:%02u",
                   system_time.wYear,
                   system_time.wMonth,
                   system_time.wDay,
                   system_time.wHour,
                   system_time.wMinute);
        return buffer;
    }

    std::wstring FormatDuration(double seconds)
    {
        if (!std::isfinite(seconds) || seconds < 0)
        {
            return {};
        }

        const unsigned long long total = static_cast<unsigned long long>(seconds + 0.5);
        const unsigned long long hours = total / 3600;
        const unsigned long long minutes = (total % 3600) / 60;
        const unsigned long long rest = total % 60;

        wchar_t buffer[32]{};
        if (hours > 0)
        {
            swprintf_s(buffer, L"%llu:%02llu:%02llu", hours, minutes, rest);
        }
        else
        {
            swprintf_s(buffer, L"%llu:%02llu", minutes, rest);
        }

        return buffer;
    }

    std::wstring FormatExposure(double seconds)
    {
        if (!std::isfinite(seconds) || seconds <= 0)
        {
            return {};
        }

        wchar_t buffer[32]{};
        if (seconds < 1.0)
        {
            swprintf_s(buffer, L"1/%.0f s", 1.0 / seconds);
        }
        else
        {
            swprintf_s(buffer, L"%.1f s", seconds);
        }

        return buffer;
    }

    std::wstring FormatBitrate(double bits_per_second)
    {
        if (!std::isfinite(bits_per_second) || bits_per_second <= 0)
        {
            return {};
        }

        wchar_t buffer[32]{};
        if (bits_per_second >= 1000000.0)
        {
            swprintf_s(buffer, L"%.1f Mbps", bits_per_second / 1000000.0);
        }
        else if (bits_per_second >= 1000.0)
        {
            swprintf_s(buffer, L"%.0f kbps", bits_per_second / 1000.0);
        }
        else
        {
            swprintf_s(buffer, L"%.0f bps", bits_per_second);
        }

        return buffer;
    }

    // The Shell sometimes exposes only the FourCC of a video stream instead of a
    // readable compression name (AVI in particular). Decode it to four characters.
    std::wstring FormatFourCC(double value)
    {
        if (!std::isfinite(value) || value <= 0 || value > 0xFFFFFFFFull)
        {
            return {};
        }

        const DWORD code = static_cast<DWORD>(value);
        wchar_t text[5]{};
        for (int index = 0; index < 4; ++index)
        {
            const BYTE byte = static_cast<BYTE>((code >> (index * 8)) & 0xFF);
            text[index] = (byte >= 0x20 && byte <= 0x7E) ? static_cast<wchar_t>(byte) : L'?';
        }

        return text;
    }

    // The Shell reports codecs either as a readable name or as a Media Foundation
    // subtype GUID such as {34363248-...} (H264) or {00001610-...} (AAC). Decode the
    // GUID so a tooltip never shows a raw 36-character identifier.
    std::wstring CodecName(const std::wstring& raw)
    {
        if (raw.empty())
        {
            return {};
        }
        if (raw.front() != L'{')
        {
            return raw;
        }

        unsigned int code = 0;
        if (swscanf_s(raw.c_str() + 1, L"%8x", &code) != 1)
        {
            return {};
        }

        // Subtypes whose FourCC is not printable ASCII.
        switch (code)
        {
        case 0x00001610: return L"AAC";
        case 0x00000055: return L"MP3";
        case 0x00000001:
        case 0x00000003: return L"PCM";
        case 0x00000161:
        case 0x00000162: return L"WMA";
        case 0x00000092: return L"AC-3";
        case 0x0000F1AC: return L"FLAC";
        default:
            break;
        }

        wchar_t fourcc[5]{};
        for (int index = 0; index < 4; ++index)
        {
            const BYTE byte = static_cast<BYTE>((code >> (index * 8)) & 0xFF);
            if (byte < 0x20 || byte > 0x7E)
            {
                return {};
            }
            fourcc[index] = static_cast<wchar_t>(byte);
        }

        return fourcc;
    }

    bool GetStringValue(IPropertyStore* store, REFPROPERTYKEY key, std::wstring& out)
    {
        PROPVARIANT value{};
        if (FAILED(store->GetValue(key, &value)))
        {
            return false;
        }

        bool found = false;
        if (value.vt == VT_LPWSTR && value.pwszVal && value.pwszVal[0] != L'\0')
        {
            out = value.pwszVal;
            found = true;
        }

        PropVariantClear(&value);
        return found;
    }

    // The Shell reports the same conceptual value as VT_UI4, VT_I4, VT_UI8 or VT_R8
    // depending on the property handler, so all common numeric variants are accepted.
    bool GetNumericValue(IPropertyStore* store, REFPROPERTYKEY key, double& out)
    {
        PROPVARIANT value{};
        if (FAILED(store->GetValue(key, &value)))
        {
            return false;
        }

        bool found = false;
        switch (value.vt)
        {
        case VT_UI4:
            out = static_cast<double>(value.uintVal);
            found = value.uintVal > 0;
            break;
        case VT_I4:
            out = static_cast<double>(value.lVal);
            found = value.lVal > 0;
            break;
        case VT_UI8:
            out = static_cast<double>(value.uhVal.QuadPart);
            found = value.uhVal.QuadPart > 0;
            break;
        case VT_I8:
            out = static_cast<double>(value.hVal.QuadPart);
            found = value.hVal.QuadPart > 0;
            break;
        case VT_R8:
            out = value.dblVal;
            found = std::isfinite(value.dblVal) && value.dblVal > 0;
            break;
        case VT_R4:
            out = static_cast<double>(value.fltVal);
            found = std::isfinite(value.fltVal) && value.fltVal > 0;
            break;
        default:
            break;
        }

        PropVariantClear(&value);
        return found;
    }

    bool GetFileTimeValue(IPropertyStore* store, REFPROPERTYKEY key, FILETIME& out)
    {
        PROPVARIANT value{};
        if (FAILED(store->GetValue(key, &value)))
        {
            return false;
        }

        bool found = false;
        if (value.vt == VT_FILETIME &&
            (value.filetime.dwLowDateTime != 0 || value.filetime.dwHighDateTime != 0))
        {
            out = value.filetime;
            found = true;
        }

        PropVariantClear(&value);
        return found;
    }

    // The signer of the embedded PKCS#7 blob. WinTrust itself only reports a verdict,
    // so the name is read from the same store the certificate was verified against.
    std::wstring ReadSignerName(const std::wstring& path)
    {
        HCERTSTORE store = nullptr;
        HCRYPTMSG message = nullptr;
        DWORD encoding = 0;
        DWORD content_type = 0;
        DWORD format_type = 0;

        if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE,
                              path.c_str(),
                              CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                              CERT_QUERY_FORMAT_FLAG_BINARY,
                              0,
                              &encoding,
                              &content_type,
                              &format_type,
                              &store,
                              &message,
                              nullptr))
        {
            return {};
        }

        std::wstring result;
        DWORD size = 0;
        if (CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &size) && size > 0)
        {
            std::vector<BYTE> buffer(size);
            auto* signer = reinterpret_cast<PCMSG_SIGNER_INFO>(buffer.data());
            if (CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, buffer.data(), &size))
            {
                CERT_INFO certificate{};
                certificate.Issuer = signer->Issuer;
                certificate.SerialNumber = signer->SerialNumber;

                PCCERT_CONTEXT context = CertFindCertificateInStore(store,
                                                                     encoding,
                                                                     0,
                                                                     CERT_FIND_SUBJECT_CERT,
                                                                     &certificate,
                                                                     nullptr);
                if (context)
                {
                    const DWORD length = CertGetNameStringW(context,
                                                             CERT_NAME_SIMPLE_DISPLAY_TYPE,
                                                             0,
                                                             nullptr,
                                                             nullptr,
                                                             0);
                    if (length > 1)
                    {
                        std::wstring name(length, L'\0');
                        CertGetNameStringW(context,
                                           CERT_NAME_SIMPLE_DISPLAY_TYPE,
                                           0,
                                           nullptr,
                                           name.data(),
                                           length);
                        name.resize(wcslen(name.c_str()));
                        result = name;
                    }

                    CertFreeCertificateContext(context);
                }
            }
        }

        if (message)
        {
            CryptMsgClose(message);
        }
        if (store)
        {
            CertCloseStore(store, 0);
        }

        return result;
    }

    bool IsSignedBinary(const std::wstring& path)
    {
        const wchar_t* extension = PathFindExtensionW(path.c_str());
        if (!extension || *extension == L'\0')
        {
            return false;
        }

        static const std::array<const wchar_t*, 10> kTypes = {
            L".exe", L".dll", L".sys", L".ocx", L".drv",
            L".msi", L".msp", L".msm", L".msix", L".msiz",
        };

        return std::any_of(kTypes.begin(), kTypes.end(), [extension](const wchar_t* type) {
            return _wcsicmp(extension, type) == 0;
        });
    }

    std::wstring SignatureText(const std::wstring& path)
    {
        if (!IsSignedBinary(path))
        {
            return {};
        }

        WINTRUST_FILE_INFO file{};
        file.cbStruct = sizeof(file);
        file.pcwszFilePath = path.c_str();

        GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
        WINTRUST_DATA data{};
        data.cbStruct = sizeof(data);
        data.dwUIChoice = WTD_UI_NONE;
        // A tooltip must never stall on a revocation server or pop up a dialog.
        data.fdwRevocationChecks = WTD_REVOKE_NONE;
        data.dwUnionChoice = WTD_CHOICE_FILE;
        data.pFile = &file;
        data.dwStateAction = WTD_STATEACTION_VERIFY;
        data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_USE_DEFAULT_OSVER_CHECK;

        const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);

        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);

        if (status != ERROR_SUCCESS)
        {
            return i18n::Get(StringId::InfoNotSigned);
        }

        const std::wstring signer = ReadSignerName(path);
        return signer.empty() ? i18n::Get(StringId::InfoSigned)
                              : i18n::Format(StringId::InfoSignedBy, signer);
    }

    void AppendIf(std::wstring& text, const std::wstring& line)
    {
        if (line.empty())
        {
            return;
        }

        if (!text.empty())
        {
            text += L'\n';
        }

        text += line;
    }

    bool AppendImageInfo(std::wstring& text, IPropertyStore* store)
    {
        double width = 0.0;
        double height = 0.0;
        GetNumericValue(store, PKEY_Image_HorizontalSize, width);
        GetNumericValue(store, PKEY_Image_VerticalSize, height);

        bool dimensions_added = false;
        if (width > 0 && height > 0)
        {
            wchar_t dimensions[64]{};
            swprintf_s(dimensions, L"%gx%g", width, height);
            AppendIf(text, i18n::Format(StringId::InfoDimensions, dimensions));
            dimensions_added = true;
        }

        std::wstring camera;
        GetStringValue(store, PKEY_Photo_CameraModel, camera);

        FILETIME taken{};
        std::wstring taken_text;
        if (GetFileTimeValue(store, PKEY_Photo_DateTaken, taken))
        {
            taken_text = FormatFileTime(taken);
        }

        std::wstring exif;
        if (!camera.empty())
        {
            exif = i18n::Format(StringId::InfoCamera, camera);
        }
        if (!taken_text.empty())
        {
            AppendIf(exif, i18n::Format(StringId::InfoTaken, taken_text));
        }

        AppendIf(text, exif.empty() ? std::wstring{} : i18n::Format(StringId::InfoExif, exif));

        std::wstring settings;
        double value = 0.0;
        if (GetNumericValue(store, PKEY_Photo_ISOSpeed, value))
        {
            wchar_t iso[32]{};
            swprintf_s(iso, L"ISO %g", value);
            AppendIf(settings, iso);
        }
        if (GetNumericValue(store, PKEY_Photo_FNumber, value))
        {
            wchar_t aperture[32]{};
            swprintf_s(aperture, L"f/%g", value);
            AppendIf(settings, aperture);
        }
        if (GetNumericValue(store, PKEY_Photo_ExposureTime, value))
        {
            AppendIf(settings, FormatExposure(value));
        }
        if (GetNumericValue(store, PKEY_Photo_FocalLength, value))
        {
            wchar_t focal[32]{};
            swprintf_s(focal, L"%g mm", value);
            AppendIf(settings, focal);
        }
        if (!settings.empty())
        {
            AppendIf(text, i18n::Format(StringId::InfoSettings, settings));
        }

        return dimensions_added;
    }

    void AppendMediaInfo(std::wstring& text, IPropertyStore* store, bool dimensions_added)
    {
        double ticks = 0.0;
        if (GetNumericValue(store, PKEY_Media_Duration, ticks))
        {
            const std::wstring duration = FormatDuration(ticks / 10000000.0);
            if (!duration.empty())
            {
                AppendIf(text, i18n::Format(StringId::InfoDuration, duration));
            }
        }

        double width = 0.0;
        double height = 0.0;
        GetNumericValue(store, PKEY_Video_FrameWidth, width);
        GetNumericValue(store, PKEY_Video_FrameHeight, height);
        if (!dimensions_added && width > 0 && height > 0)
        {
            wchar_t dimensions[64]{};
            swprintf_s(dimensions, L"%gx%g", width, height);
            AppendIf(text, i18n::Format(StringId::InfoDimensions, dimensions));
        }

        std::wstring video_codec;
        if (GetStringValue(store, PKEY_Video_Compression, video_codec))
        {
            video_codec = CodecName(video_codec);
        }
        if (video_codec.empty())
        {
            double fourcc = 0;
            if (GetNumericValue(store, PKEY_Video_FourCC, fourcc))
            {
                video_codec = FormatFourCC(fourcc);
            }
        }
        double video_bitrate = 0;
        GetNumericValue(store, PKEY_Video_EncodingBitrate, video_bitrate);

        if (!video_codec.empty() || video_bitrate > 0)
        {
            std::wstring video = video_codec;
            const std::wstring bitrate = FormatBitrate(video_bitrate);
            if (!video.empty() && !bitrate.empty())
            {
                video += L" · ";
            }
            video += bitrate;
            AppendIf(text, i18n::Format(StringId::InfoVideoFormat, video));
        }

        std::wstring audio_codec;
        if (GetStringValue(store, PKEY_Audio_Compression, audio_codec) ||
            GetStringValue(store, PKEY_Audio_Format, audio_codec))
        {
            audio_codec = CodecName(audio_codec);
        }
        if (audio_codec.empty())
        {
            double fourcc = 0;
            if (GetNumericValue(store, PKEY_Audio_Compression, fourcc))
            {
                audio_codec = FormatFourCC(fourcc);
            }
        }
        double audio_bitrate = 0;
        GetNumericValue(store, PKEY_Audio_EncodingBitrate, audio_bitrate);

        if (!audio_codec.empty() || audio_bitrate > 0)
        {
            std::wstring audio = audio_codec;
            const std::wstring bitrate = FormatBitrate(audio_bitrate);
            if (!audio.empty() && !bitrate.empty())
            {
                audio += L" · ";
            }
            audio += bitrate;
            AppendIf(text, i18n::Format(StringId::InfoAudioFormat, audio));
        }
    }
}

std::wstring file_info_tip::Build(const FileItem& item)
{
    std::wstring text;

    if (!item.name.empty())
    {
        AppendIf(text, i18n::Format(StringId::InfoName, item.name));
    }
    if (!item.path.empty())
    {
        AppendIf(text, i18n::Format(StringId::InfoPath, item.path.wstring()));
    }

    if (!item.is_folder)
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard, &data))
        {
            const unsigned long long size =
                (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            AppendIf(text, i18n::Format(StringId::SizeFormat, FormatBytes(size)));

            const std::wstring modified = FormatFileTime(data.ftLastWriteTime);
            if (!modified.empty())
            {
                AppendIf(text, i18n::Format(StringId::ModifiedFormat, modified));
            }
        }
    }

    CComPtr<IPropertyStore> store;
    if (!item.is_folder &&
        SUCCEEDED(SHGetPropertyStoreFromParsingName(item.path.c_str(),
                                                    nullptr,
                                                    GPS_DEFAULT,
                                                    IID_PPV_ARGS(&store))) &&
        store)
    {
        const bool dimensions_added = AppendImageInfo(text, store);
        AppendMediaInfo(text, store, dimensions_added);
    }

    std::wstring signature;
    if (!item.is_folder)
    {
        signature = SignatureText(item.path.wstring());
    }
    if (!signature.empty())
    {
        AppendIf(text, i18n::Format(StringId::InfoSignature, signature));
    }

    return text;
}
