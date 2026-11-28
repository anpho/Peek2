#pragma once

#include "IPreviewer.h"

class ShellThumbnailPreviewer final : public IPreviewer
{
public:
    ~ShellThumbnailPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;

    // The size of the thumbnail. The window follows it, so that the picture is not shown
    // with black bars around it.
    SIZE ContentSize() const override { return m_size; }

    void Paint(HDC dc, const RECT& client) override;

private:
    HBITMAP m_bitmap = nullptr;
    SIZE m_size{};
};
