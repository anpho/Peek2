#pragma once

#include "IPreviewer.h"
#include "Localization.h"

class InfoPreviewer final : public IPreviewer
{
public:
    explicit InfoPreviewer(StringId message = StringId::PreviewUnavailable);
    ~InfoPreviewer() override { ReleaseIcon(); }

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;

private:
    FileItem m_item;
    StringId m_message = StringId::PreviewUnavailable;
    HICON m_icon = nullptr;
    std::wstring m_size_text;
    std::wstring m_modified_text;

    void ReleaseIcon();
};
