#pragma once

#include "Model/FileItem.h"

class IPreviewer
{
public:
    virtual ~IPreviewer() = default;

    virtual bool Load(const FileItem& item) = 0;
    virtual SIZE PreferredSize() const = 0;
    virtual void Paint(HDC dc, const RECT& client) = 0;
};
