"""Extracts the icon of a file and writes it as a picture.

The script is used to check which icon the built files carry, because the
icon of the installer is easy to overlook.
"""

import ctypes
import os
import struct
import sys
import zlib
from ctypes import wintypes

SHGFI_ICON = 0x00000100
SHGFI_LARGEICON = 0x00000000
SMALL_ICON_SIZE = 64


class SHFILEINFOW(ctypes.Structure):
    _fields_ = [("hIcon", wintypes.HICON),
                ("iIcon", ctypes.c_int),
                ("dwAttributes", wintypes.DWORD),
                ("szDisplayName", wintypes.WCHAR * 260),
                ("szTypeName", wintypes.WCHAR * 80)]


class BIH(ctypes.Structure):
    _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
                ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                ("biSizeImage", wintypes.DWORD), ("biXPelsPerMeter", wintypes.LONG),
                ("biYPelsPerMeter", wintypes.LONG), ("biClrUsed", wintypes.DWORD),
                ("biClrImportant", wintypes.DWORD)]


class BI(ctypes.Structure):
    _fields_ = [("bmiHeader", BIH), ("bmiColors", wintypes.DWORD * 3)]


def extract(path):
    """Returns the pixels of the icon of the file as (width, height, rgba bytes)."""
    user32 = ctypes.windll.user32
    shell32 = ctypes.windll.shell32
    gdi32 = ctypes.windll.gdi32

    info = SHFILEINFOW()
    result = shell32.SHGetFileInfoW(ctypes.c_wchar_p(path), 0, ctypes.byref(info),
                                     ctypes.sizeof(info), SHGFI_ICON | SHGFI_LARGEICON)
    if not result or not info.hIcon:
        return None

    screen = user32.GetDC(None)
    memory = gdi32.CreateCompatibleDC(screen)

    header = BI()
    header.bmiHeader.biSize = ctypes.sizeof(BIH)
    header.bmiHeader.biWidth = SMALL_ICON_SIZE
    header.bmiHeader.biHeight = -SMALL_ICON_SIZE
    header.bmiHeader.biPlanes = 1
    header.bmiHeader.biBitCount = 32
    bits = ctypes.c_void_p()
    bitmap = gdi32.CreateDIBSection(memory, ctypes.byref(header), 0, ctypes.byref(bits), None, 0)
    old = gdi32.SelectObject(memory, bitmap)

    gdi32.DrawIconEx(memory, 0, 0, info.hIcon, SMALL_ICON_SIZE, SMALL_ICON_SIZE, 0, None, 0)
    data = ctypes.string_at(bits, SMALL_ICON_SIZE * SMALL_ICON_SIZE * 4)

    pixels = bytearray()
    for y in range(SMALL_ICON_SIZE):
        row = data[y * SMALL_ICON_SIZE * 4:(y + 1) * SMALL_ICON_SIZE * 4]
        for x in range(SMALL_ICON_SIZE):
            b, g, r, a = row[x * 4:x * 4 + 4]
            pixels += bytes((r, g, b, a))

    gdi32.SelectObject(memory, old)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(memory)
    user32.ReleaseDC(None, screen)
    user32.DestroyIcon(info.hIcon)
    return SMALL_ICON_SIZE, SMALL_ICON_SIZE, bytes(pixels)


def write_png(path, width, height, rgba):
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            raw += rgba[(y * width + x) * 4:(y * width + x) * 4 + 3]

    def chunk(tag, payload):
        return (struct.pack(">I", len(payload)) + tag + payload +
                struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b""))
    open(path, "wb").write(png)


def main():
    for source in sys.argv[1:]:
        if not os.path.exists(source):
            print(f"{source}: 不存在")
            continue
        result = extract(source)
        if not result:
            print(f"{source}: 没有图标")
            continue
        width, height, pixels = result
        target = os.path.join(os.path.dirname(os.path.abspath(source)),
                              "iconof_" + os.path.basename(source) + ".png")
        write_png(target, width, height, pixels)
        print(f"{source} -> {target}")


if __name__ == "__main__":
    main()
