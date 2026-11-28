"""Creates the pictures of the installer.

The installer of the upstream carried the artwork of the upstream. This script
draws the pictures of this project instead: the icon of the program and the
backgrounds of the windows of the installer.
"""

import importlib.util
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IMAGES = os.path.join(ROOT, "installer", "Peek2SetupVNext", "Images")
THEME = os.path.join(ROOT, "installer", "Peek2SetupVNext")


def load_tools():
    """The helpers that read and write the pictures."""
    spec = importlib.util.spec_from_file_location("make_icons",
                                                  os.path.join(ROOT, "tools", "build", "make-icons.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def blank(width, height, color):
    """A picture of one color."""
    pixels = bytearray()
    for _ in range(width * height):
        pixels += bytes(color)
    return load_tools().Picture(width, height, 3, pixels)


def blend(base, overlay, x, y):
    """Puts a picture into another one, with the alpha of the overlay."""
    for row in range(overlay.height):
        for column in range(overlay.width):
            offset = (row * overlay.width + column) * overlay.channels
            alpha = overlay.pixels[offset + 3] if overlay.channels == 4 else 255
            if alpha == 0:
                continue
            target = ((y + row) * base.width + (x + column)) * base.channels
            for channel in range(3):
                value = overlay.pixels[offset + channel]
                old = base.pixels[target + channel]
                base.pixels[target + channel] = int(value * alpha / 255 + old * (255 - alpha) / 255)


def main():
    tools = load_tools()
    source = tools.read_png(os.path.join(ROOT, "icon.png"))
    print(f"source icon.png: {source.width}x{source.height}")

    # The icon with rounded corners, the same one the program shows.
    icon = tools.with_alpha(source, 255)
    mask = tools.rounded_mask(source.width, source.height, int(source.width * tools.CORNER_RADIUS))
    icon = tools.apply_mask(icon, mask)

    # The small logo of the windows of the installer.
    small = tools.resize(icon, 44, 44)
    os.makedirs(IMAGES, exist_ok=True)
    open(os.path.join(IMAGES, "logo44.png"), "wb").write(tools.write_png(small))
    print("wrote Images/logo44.png")

    # The logo of the theme of the bootstrapper is shown with a size of 64 pixels.
    medium = tools.resize(icon, 64, 64)
    open(os.path.join(THEME, "logo.png"), "wb").write(tools.write_png(medium))
    print("wrote logo.png")

    # The banner of the dialogs of the installer: the logo sits on the right.
    banner = blank(493, 58, (255, 255, 255))
    blend(banner, small, 493 - 44 - 10, 7)
    open(os.path.join(IMAGES, "banner.png"), "wb").write(tools.write_png(banner))
    print("wrote Images/banner.png")

    # The background of the dialogs: a panel with the logo on the left.
    dialog = blank(493, 312, (255, 255, 255))
    panel = blank(160, 312, (243, 244, 246))
    for row in range(312):
        for column in range(160):
            offset = (row * dialog.width + column) * dialog.channels
            dialog.pixels[offset:offset + 3] = panel.pixels[0:3]
    blend(dialog, medium, 48, 124)
    open(os.path.join(IMAGES, "dialog.png"), "wb").write(tools.write_png(dialog))
    print("wrote Images/dialog.png")

    return 0


if __name__ == "__main__":
    sys.exit(main())
