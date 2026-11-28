"""Creates the icon files of the application from a single picture.

The script reads a PNG file, scales it down to the sizes Windows asks for and writes
the result as a multi size ICO file. It is used to keep the icon of the preview window
and the icons in the tray in sync with the picture in the root of the repository.

Usage:
    python tools/build/make-icons.py --source icon.png
"""
import argparse
import os
import struct
import sys
import zlib

# The sizes Windows asks for. The icon of the preview window and the icons in the
# notification area are shown in all of them.
SIZES = (16, 24, 32, 48, 64, 128, 256)

# The radius of the rounded corners of the picture, as a part of its width.
CORNER_RADIUS = 0.16


# --------------------------------------------------------------------------- PNG


class Picture:
    """A picture with straight RGB or RGBA pixels."""

    def __init__(self, width, height, channels, pixels):
        self.width = width
        self.height = height
        self.channels = channels
        self.pixels = pixels

    def pixel(self, x, y):
        offset = (y * self.width + x) * self.channels
        return self.pixels[offset:offset + self.channels]


def read_png(path):
    """Reads a PNG file with eight bits per channel and no interlacing."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file: " + path)

    width = height = bit_depth = color_type = 0
    compressed = bytearray()
    offset = 8
    while offset < len(data):
        length = struct.unpack(">I", data[offset:offset + 4])[0]
        kind = data[offset + 4:offset + 8]
        payload = data[offset + 8:offset + 8 + length]
        if kind == b"IHDR":
            width, height, bit_depth, color_type = struct.unpack(">IIBB", payload[:10])
        elif kind == b"IDAT":
            compressed += payload
        elif kind == b"IEND":
            break
        offset += 12 + length

    if bit_depth != 8:
        raise ValueError("only eight bits per channel are supported")
    if color_type not in (2, 6):
        raise ValueError("only RGB and RGBA pictures are supported")

    channels = 3 if color_type == 2 else 4
    raw = zlib.decompress(bytes(compressed))
    stride = width * channels
    pixels = bytearray(width * height * channels)

    previous = bytearray(stride)
    position = 0
    for y in range(height):
        filter_type = raw[position]
        position += 1
        line = bytearray(raw[position:position + stride])
        position += stride

        if filter_type == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif filter_type == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                up = previous[i]
                up_left = previous[i - channels] if i >= channels else 0
                estimate = left + up - up_left
                distance_left = abs(estimate - left)
                distance_up = abs(estimate - up)
                distance_up_left = abs(estimate - up_left)
                if distance_left <= distance_up and distance_left <= distance_up_left:
                    neighbor = left
                elif distance_up <= distance_up_left:
                    neighbor = up
                else:
                    neighbor = up_left
                line[i] = (line[i] + neighbor) & 0xFF

        pixels[y * stride:(y + 1) * stride] = line
        previous = line

    return Picture(width, height, channels, pixels)


def write_png(picture):
    """Writes the picture as a PNG file with a single, uncompressed filter."""
    stride = picture.width * picture.channels
    raw = bytearray()
    for y in range(picture.height):
        raw.append(0)
        raw += picture.pixels[y * stride:(y + 1) * stride]

    def chunk(tag, payload):
        return (struct.pack(">I", len(payload)) + tag + payload +
                struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))

    color_type = 2 if picture.channels == 3 else 6
    header = struct.pack(">IIBBBBB", picture.width, picture.height, 8, color_type, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


# ------------------------------------------------------------------------ scaling


def halve(picture):
    """Averages the pixels of every second row and column."""
    width = picture.width // 2
    height = picture.height // 2
    channels = picture.channels
    source = picture.pixels
    result = bytearray(width * height * channels)

    for y in range(height):
        top = y * 2 * picture.width * channels
        bottom = top + picture.width * channels
        for x in range(width):
            left = x * 2 * channels
            right = left + channels
            target = (y * width + x) * channels
            for c in range(channels):
                result[target + c] = (source[top + left + c] + source[top + right + c] +
                                      source[bottom + left + c] + source[bottom + right + c]) >> 2

    return Picture(width, height, channels, result)


def resize(picture, width, height):
    """Scales the picture down to the given size, averaging the covered pixels."""
    if picture.width == width and picture.height == height:
        return picture

    channels = picture.channels
    source = picture.pixels
    source_width = picture.width
    result = bytearray(width * height * channels)

    # The source area of every target pixel. The borders are shared by the neighbouring
    # pixels, so that no source pixel is lost.
    for y in range(height):
        top = (y * picture.height) // height
        bottom = max(top + 1, ((y + 1) * picture.height) // height)
        for x in range(width):
            left = (x * picture.width) // width
            right = max(left + 1, ((x + 1) * picture.width) // width)
            target = (y * width + x) * channels
            for c in range(channels):
                total = 0
                count = 0
                for source_y in range(top, bottom):
                    row = source_y * source_width * channels
                    for source_x in range(left, right):
                        total += source[row + source_x * channels + c]
                        count += 1
                result[target + c] = total // count

    return Picture(width, height, channels, result)


def scaled_copies(picture, sizes):
    """Scales the picture to every requested size, reusing the intermediate results."""
    chain = []
    current = picture
    while current.width > max(sizes) * 2 and current.width % 2 == 0 and current.height % 2 == 0:
        current = halve(current)
        chain.append(current)

    results = {}
    for size in sizes:
        # The closest picture of the chain that is still larger than the target.
        source = chain[-1]
        for candidate in reversed(chain):
            if candidate.width >= size:
                source = candidate
                break
        results[size] = resize(source, size, size)

    return results


# -------------------------------------------------------------------------- masks


def with_alpha(picture, alpha):
    """Adds an alpha channel to a picture without one."""
    if picture.channels == 4:
        return picture

    pixels = bytearray()
    for index in range(0, len(picture.pixels), 3):
        pixels += picture.pixels[index:index + 3]
        pixels.append(alpha)

    return Picture(picture.width, picture.height, 4, pixels)


def rounded_mask(width, height, radius):
    """The alpha values of a rounded rectangle."""
    alpha = bytearray(width * height)
    for y in range(height):
        dy = 0.0
        if y < radius:
            dy = radius - y
        elif y >= height - radius:
            dy = y - (height - radius - 1)
        for x in range(width):
            dx = 0.0
            if x < radius:
                dx = radius - x
            elif x >= width - radius:
                dx = x - (width - radius - 1)
            if dx == 0.0 and dy == 0.0:
                alpha[y * width + x] = 255
            elif dx * dx + dy * dy <= radius * radius:
                alpha[y * width + x] = 255
    return alpha


def apply_mask(picture, alpha):
    """Uses the given alpha values for a picture with an alpha channel."""
    pixels = bytearray(picture.pixels)
    for index in range(picture.width * picture.height):
        pixels[index * picture.channels + 3] = alpha[index]
    return Picture(picture.width, picture.height, picture.channels, pixels)


def silhouette(picture, color):
    """Turns the picture into a single color, using the brightness as the shape.

    The light parts of the picture - the paper and the background - become
    transparent, so that only the dark parts of the drawing are left. The result is
    the shape that is used for the icon in the notification area.
    """
    channels = picture.channels
    result = bytearray(picture.width * picture.height * 4)
    for index in range(picture.width * picture.height):
        offset = index * channels
        red = picture.pixels[offset]
        green = picture.pixels[offset + 1]
        blue = picture.pixels[offset + 2]
        brightness = (red * 299 + green * 587 + blue * 114) // 1000
        alpha = 255 - brightness
        if alpha < 40:
            alpha = 0
        target = index * 4
        result[target] = color[0]
        result[target + 1] = color[1]
        result[target + 2] = color[2]
        result[target + 3] = alpha

    return Picture(picture.width, picture.height, 4, result)


def with_badge(picture, color):
    """Puts a small dot in the lower right corner, marking an available update."""
    channels = picture.channels
    result = bytearray(picture.pixels)
    width = picture.width
    height = picture.height
    radius = max(2, width // 14)
    border = max(1, width // 32)
    center_x = width - radius - border - max(1, width // 24)
    center_y = height - radius - border - max(1, height // 24)

    # The dot gets a white rim, so that it stays visible on a light background.
    for ring, ring_color in ((radius + border, (255, 255, 255)), (radius, color)):
        for y in range(height):
            for x in range(width):
                distance = ((x - center_x) ** 2 + (y - center_y) ** 2) ** 0.5
                if distance > ring:
                    continue
                offset = (y * width + x) * channels
                if channels == 4 and result[offset + 3] < 128:
                    continue
                result[offset] = ring_color[0]
                result[offset + 1] = ring_color[1]
                result[offset + 2] = ring_color[2]
                if channels == 4:
                    result[offset + 3] = 255

    return Picture(width, height, channels, result)


# --------------------------------------------------------------------------- ICO


def write_ico(pictures, path):
    """Writes the pictures as a multi size icon file."""
    entries = []
    offset = 6 + 16 * len(pictures)

    for size, picture in pictures:
        data = write_png(picture)
        entries.append(struct.pack("<BBBBHHII",
                                   0 if size >= 256 else size,
                                   0 if size >= 256 else size,
                                   0, 0, 1, 32, len(data), offset))
        offset += len(data)

    with open(path, "wb") as handle:
        handle.write(struct.pack("<HHH", 0, 1, len(pictures)))
        for entry in entries:
            handle.write(entry)
        for _, picture in pictures:
            handle.write(write_png(picture))


# -------------------------------------------------------------------------- program


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="icon.png", help="the picture to use")
    parser.add_argument("--preview", default="src/modules/peek/Peek.UI.Native/Assets/Peek/Icon.ico")
    parser.add_argument("--tray", default="src/runner/svgs")
    arguments = parser.parse_args()

    source = read_png(arguments.source)
    print(f"source {arguments.source}: {source.width}x{source.height}")

    # The colored icon of the preview window and of the notification area. The corners
    # are rounded, so that the icon does not look like a block on a dark background.
    color_picture = with_alpha(source, 255)
    mask = rounded_mask(source.width, source.height, int(source.width * CORNER_RADIUS))
    color_picture = apply_mask(color_picture, mask)

    # The icon of the notification area is a single color, because it has to stay
    # readable on the light and on the dark task bar.
    dark_picture = silhouette(source, (0x3A, 0x3A, 0x3A))
    white_picture = silhouette(source, (0xFF, 0xFF, 0xFF))

    update_color = with_badge(color_picture, (0x0A, 0x64, 0xD8))
    update_dark = with_badge(dark_picture, (0x0A, 0x64, 0xD8))
    update_white = with_badge(white_picture, (0x0A, 0x64, 0xD8))

    targets = [
        (arguments.preview, color_picture),
        (os.path.join(arguments.tray, "icon.ico"), color_picture),
        (os.path.join(arguments.tray, "PowerToysDark.ico"), dark_picture),
        (os.path.join(arguments.tray, "PowerToysWhite.ico"), white_picture),
        (os.path.join(arguments.tray, "iconUpdate.ico"), update_color),
        (os.path.join(arguments.tray, "PowerToysDarkUpdate.ico"), update_dark),
        (os.path.join(arguments.tray, "PowerToysWhiteUpdate.ico"), update_white),
    ]

    for path, picture in targets:
        copies = scaled_copies(picture, SIZES)
        write_ico([(size, copies[size]) for size in SIZES], path)
        print(f"wrote {path} ({len(SIZES)} sizes)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
