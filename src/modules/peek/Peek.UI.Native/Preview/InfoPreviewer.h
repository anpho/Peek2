#pragma once

#include "IPreviewer.h"
#include "Localization.h"

#include <atomic>
#include <thread>

class InfoPreviewer final : public IPreviewer
{
public:
    explicit InfoPreviewer(StringId message = StringId::PreviewUnavailable);
    ~InfoPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;

    void SetHostWindow(HWND window) override;
    void OnRenderCompleted() override;

private:

    FileItem m_item;
    StringId m_message = StringId::PreviewUnavailable;
    HICON m_icon = nullptr;
    std::wstring m_size_text;
    std::wstring m_modified_text;
    // Filled from a 1 KiB content sniff, so the fallback page says what the file
    // actually is instead of just "Preview not available".
    std::wstring m_type_text;
    std::wstring m_mime_text;
    std::wstring m_encoding_text;
    std::wstring m_detection_text;

    // Folder statistics are computed on a worker thread and published through
    // atomics. The worker posts a refresh message as it goes, so a large folder
    // shows growing counts instead of a single long wait.
    std::atomic<HWND> m_notify_hwnd{ nullptr };
    std::thread m_stats_thread;
    std::atomic<unsigned int> m_stats_generation{ 0 };
    std::atomic<unsigned long long> m_file_count{ 0 };
    std::atomic<unsigned long long> m_total_bytes{ 0 };
    std::atomic_bool m_stats_failed{ false };
    std::atomic_bool m_stats_done{ false };

    void ReleaseIcon();
    void StopStats();
    void StartFolderStats();
};
