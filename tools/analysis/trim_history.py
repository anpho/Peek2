"""Rebuilds the history of the project without the history of the upstream.

The commits of this project are kept as they are, with their own trees, their
author, their date and their message. Only the commit that came from the
upstream repository is dropped, so that the repository does not carry the
sources of the upstream program.

The files of the upstream that the project never used are dropped from every
tree as well. They are the screenshots of the other modules of the upstream
and the runtime of the web view, which alone made the repository bigger than
the project. The last commit of the project already removed them, so nothing
changes in the result of the work.

The script uses the plumbing of git, so that the result does not depend on the
state of the working tree.
"""

import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
UPSTREAM = "9ddd86d755c839302267ad55eeb35cd851f70544"
ARCHIVE = "refs/heads/archive/full-history"

# The files of the upstream that the project does not use. They were removed by
# the commit that cleans up the repository, so they only add to its size.
PRUNE = [
    "doc/images",
    "doc/devdocs",
    "doc/specs",
    "installer/PowerToysSetupVNext/WebView2",
    "3rd-party/WTL10_01_Release.zip",
    ".github/skills",
    ".pipelines",
]


def git(*args, **kwargs):
    result = subprocess.run(["git"] + list(args), cwd=ROOT, capture_output=True, **kwargs)
    if result.returncode != 0:
        raise RuntimeError("git " + " ".join(args) + "\n" + result.stderr.decode("utf-8", "replace"))
    return result.stdout


def ref_exists(ref):
    """True when the reference exists."""
    return subprocess.run(["git", "show-ref", "--verify", "--quiet", ref], cwd=ROOT).returncode == 0


def commit_exists(sha):
    """True when the commit is in the repository."""
    return subprocess.run(["git", "cat-file", "-e", f"{sha}^{{commit}}"], cwd=ROOT).returncode == 0


def commits(source):
    """The commits of this project, oldest first."""
    if commit_exists(UPSTREAM):
        out = git("rev-list", "--reverse", f"{UPSTREAM}..{source}").decode().split()
    else:
        out = git("rev-list", "--reverse", source).decode().split()
    return out


def parts(commit):
    """The tree, the author, the committer and the message of a commit."""
    raw = git("cat-file", "commit", commit).decode("utf-8")
    head, _, message = raw.partition("\n\n")
    tree = author = committer = None
    for line in head.splitlines():
        if line.startswith("tree "):
            tree = line[5:].strip()
        elif line.startswith("author "):
            author = line[7:]
        elif line.startswith("committer "):
            committer = line[10:]
    return tree, author, committer, message


def identity(value):
    """Splits 'Name <mail> 1700000000 +0100' into its parts."""
    name, _, rest = value.partition(" <")
    mail, _, stamp = rest.partition("> ")
    stamp = stamp.strip()
    when = stamp.rsplit(" ", 1)[0]
    offset = stamp.rsplit(" ", 1)[1] if " " in stamp else "+0000"
    return name, mail, when, offset


def prune_tree(tree):
    """The tree without the files of the upstream that the project does not use."""
    with tempfile.NamedTemporaryFile(delete=False) as handle:
        index = handle.name

    env = dict(os.environ, GIT_INDEX_FILE=index)
    try:
        subprocess.run(["git", "read-tree", tree], cwd=ROOT, env=env, check=True,
                       capture_output=True)
        listing = subprocess.run(["git", "ls-files", "-s"], cwd=ROOT, env=env, check=True,
                                 capture_output=True).stdout.decode("utf-8")
        kept = []
        for line in listing.splitlines():
            path = line.split("\t", 1)[1]
            if any(path == p or path.startswith(p + "/") for p in PRUNE):
                continue
            kept.append(line)

        # The index is emptied first, because the list of the entries replaces
        # the index only when the index does not hold anything else.
        subprocess.run(["git", "read-tree", "--empty"], cwd=ROOT, env=env, check=True,
                       capture_output=True)
        subprocess.run(["git", "update-index", "--index-info"], cwd=ROOT, env=env, check=True,
                       input=("\n".join(kept) + "\n").encode("utf-8"), capture_output=True)
        result = subprocess.run(["git", "write-tree"], cwd=ROOT, env=env, check=True,
                                capture_output=True)
        return result.stdout.decode().strip()
    finally:
        if os.path.exists(index):
            os.remove(index)


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else "refs/heads/main"

    # Keep the old history reachable, so that nothing is lost in the working copy.
    source = ARCHIVE if ref_exists(ARCHIVE) else "refs/heads/main"
    git("branch", "-f", "archive/full-history", source.replace("refs/heads/", ""))

    parent = None
    for index, commit in enumerate(commits(source)):
        tree, author, committer, message = parts(commit)
        tree = prune_tree(tree)

        env = dict(os.environ)
        for role, value in (("AUTHOR", author), ("COMMITTER", committer)):
            name, mail, when, offset = identity(value)
            env["GIT_" + role + "_NAME"] = name
            env["GIT_" + role + "_EMAIL"] = mail
            env["GIT_" + role + "_DATE"] = when + " " + offset

        args = ["commit-tree", tree]
        if parent:
            args += ["-p", parent]
        args += ["-F", "-"]

        result = subprocess.run(["git"] + args, cwd=ROOT, input=message.encode("utf-8"),
                                capture_output=True, env=env)
        if result.returncode != 0:
            raise RuntimeError(result.stderr.decode("utf-8", "replace"))
        parent = result.stdout.decode().strip()
        print(f"{index + 1:>3} {commit[:7]} -> {parent[:7]}  {message.splitlines()[0]}")

    git("update-ref", target, parent)
    print("\nnew tip:", parent)
    return 0


if __name__ == "__main__":
    sys.exit(main())
