"""Compares the size of the sources of the upstream project with the current one.

The numbers are read from the repository, so they are the ones a reader would count.
"""
import collections
import os
import subprocess

BASE = "9ddd86d"   # the last commit of the upstream project
UPSTREAM_URL = "https://github.com/microsoft/PowerToys.git"
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

SOURCE = [".cs", ".xaml", ".cpp", ".h", ".hpp", ".c", ".cc", ".ts", ".tsx", ".js", ".py", ".ps1", ".rc"]


def git(*args):
    return subprocess.run(["git"] + list(args), cwd=ROOT, capture_output=True, text=True)


def resolve_base():
    """The commit of the upstream that this project started from.

    The history of the upstream is not part of this repository, so the commit
    is fetched from the upstream when it is not in the local repository.
    """
    if git("cat-file", "-e", f"{BASE}^{{commit}}").returncode == 0:
        return BASE

    if not git("remote", "get-url", "upstream").returncode == 0:
        git("remote", "add", "upstream", UPSTREAM_URL)

    print(f"the base commit is not in this repository, fetching it from the upstream ...")
    if git("fetch", "--quiet", "upstream", BASE).returncode == 0:
        return "FETCH_HEAD"

    if git("fetch", "--quiet", "upstream", "main").returncode == 0:
        if git("cat-file", "-e", f"{BASE}^{{commit}}").returncode == 0:
            return BASE

    raise SystemExit(
        f"the base commit {BASE} of the upstream could not be read.\n"
        f"It is not part of this repository, so it has to be fetched from\n"
        f"{UPSTREAM_URL}. The network has to allow the connection to github.com.")


def tree(rev):
    """Returns the blobs of a revision: name -> (sha, size)."""
    res = subprocess.run(["git", "ls-tree", "-r", "-l", rev], cwd=ROOT,
                         capture_output=True, text=True).stdout
    blobs = {}
    for line in res.splitlines():
        head, _, name = line.partition("\t")
        parts = head.split()
        if len(parts) == 4 and parts[1] == "blob" and parts[3].isdigit():
            if name.startswith("3rd-party/"):
                continue
            blobs[name] = (parts[2], int(parts[3]))
    return blobs


def lines_of(rev):
    """Counts the lines of every source file of a revision."""
    counts = collections.Counter()
    res = subprocess.run(["git", "grep", "-c", "", rev, "--"] + ["*" + e for e in SOURCE],
                         cwd=ROOT, capture_output=True, text=True).stdout
    for line in res.splitlines():
        _, _, rest = line.partition(":")
        name, _, count = rest.rpartition(":")
        if not count.isdigit():
            continue
        ext = ("." + name.rsplit(".", 1)[-1].lower()) if "." in name else ""
        counts[ext] += int(count)
        counts["#code"] += int(count)
    return counts


def show(rev, label):
    blobs = tree(rev)
    lines = lines_of(rev)
    total = sum(size for _, size in blobs.values())
    print(f"\n===== {label} ({rev[:7]}) =====")
    print(f"  files            {len(blobs):>6}")
    print(f"  source size      {total / 1024 / 1024:>6.1f} MB")
    print(f"  lines of code    {lines['#code']:>6}")
    for ext in (".cs", ".xaml", ".cpp", ".h", ".c", ".ts", ".tsx", ".js", ".py", ".ps1"):
        if lines[ext]:
            print(f"    {ext:<8} {lines[ext]:>7}")
    return blobs, lines


up_blobs, up_lines = show(resolve_base(), "upstream PowerToys")
now_blobs, now_lines = show("HEAD", "Peek2")


def count(blobs, suffix):
    return sum(1 for n in blobs if n.lower().endswith(suffix))


print("\n===== comparison =====")
rows = [
    ("repository files", len(up_blobs), len(now_blobs)),
    ("source size (MB)", f"{sum(s for _, s in up_blobs.values()) / 1048576:.1f}",
     f"{sum(s for _, s in now_blobs.values()) / 1048576:.1f}"),
    ("lines of code", up_lines["#code"], now_lines["#code"]),
    ("C# lines", up_lines[".cs"], now_lines[".cs"]),
    ("XAML lines", up_lines[".xaml"], now_lines[".xaml"]),
    ("C++ lines", up_lines[".cpp"] + up_lines[".h"] + up_lines[".c"],
     now_lines[".cpp"] + now_lines[".h"] + now_lines[".c"]),
    ("C# files", count(up_blobs, ".cs"), count(now_blobs, ".cs")),
    ("XAML files", count(up_blobs, ".xaml"), count(now_blobs, ".xaml")),
    ("C++ files", count(up_blobs, ".cpp") + count(up_blobs, ".h") + count(up_blobs, ".c"),
     count(now_blobs, ".cpp") + count(now_blobs, ".h") + count(now_blobs, ".c")),
    ("C++ projects", count(up_blobs, ".vcxproj"), count(now_blobs, ".vcxproj")),
    ("C# projects", count(up_blobs, ".csproj"), count(now_blobs, ".csproj")),
]
for label, up, now in rows:
    print(f"  {label:<18} {up!s:>10} -> {now!s:>10}")
