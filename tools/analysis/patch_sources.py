"""Applies changes to the sources of the project.

The files of the project are stored with windows line endings, so the search
for a text has to work with both kinds of line endings. The script replaces
the text and tells which of the changes did not match, so that a file that
was moved does not slip through.
"""

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def read(path):
    raw = open(os.path.join(ROOT, path), "rb").read()
    bom = raw.startswith(b"\xef\xbb\xbf")
    return raw, bom, raw.decode("utf-8-sig")


def write(path, raw, bom, text):
    data = text.encode("utf-8")
    if bom:
        data = b"\xef\xbb\xbf" + data
    open(os.path.join(ROOT, path), "wb").write(data)


def patch(path, pairs, count=1):
    """Replaces the texts of a file. The pairs are (old, new)."""
    raw, bom, text = read(path)
    for old, new in pairs:
        if old in text:
            text = text.replace(old, new, count)
            continue
        # The file uses the other kind of line ending.
        old_crlf = old.replace("\n", "\r\n")
        new_crlf = new.replace("\n", "\r\n")
        if old_crlf in text:
            text = text.replace(old_crlf, new_crlf, count)
            continue
        print(f"  MISSING in {path}: {old.splitlines()[0][:70] if old.splitlines() else old[:70]}")
        return False
    write(path, raw, bom, text)
    return True


def main():
    """Applies the changes that are given on the command line.

    The arguments are read from a file, so that long texts do not have to
    travel through the shell.
    """
    import json

    with open(sys.argv[1], encoding="utf-8") as handle:
        jobs = json.load(handle)

    failed = 0
    for path, pairs in jobs:
        ok = patch(path, pairs)
        print(f"  {'ok  ' if ok else 'FAIL'} {path}")
        if not ok:
            failed += 1

    print(f"\n{len(jobs) - failed} / {len(jobs)} 个文件已修改")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
