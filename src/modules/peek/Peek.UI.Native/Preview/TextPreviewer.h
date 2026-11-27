#pragma once

#include "IPreviewer.h"

class TextPreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;

private:
    std::wstring m_name;
    std::wstring m_text;
    std::wstring m_status;
};
