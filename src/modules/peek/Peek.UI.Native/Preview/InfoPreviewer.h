#pragma once

#include "IPreviewer.h"

class InfoPreviewer final : public IPreviewer
{
public:
    explicit InfoPreviewer(std::wstring message = L"Preview not available");
    ~InfoPreviewer() override { ReleaseIcon(); }

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;

private:
    FileItem m_item;
    std::wstring m_message;
    HICON m_icon = nullptr;
    std::wstring m_size_text;
    std::wstring m_modified_text;

    void ReleaseIcon();
};
