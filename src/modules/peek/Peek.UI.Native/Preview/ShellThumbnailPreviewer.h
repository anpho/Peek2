#pragma once

#include "IPreviewer.h"

class ShellThumbnailPreviewer final : public IPreviewer
{
public:
    ~ShellThumbnailPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;

private:
    HBITMAP m_bitmap = nullptr;
    SIZE m_size{};
};
