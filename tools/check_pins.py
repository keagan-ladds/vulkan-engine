#!/usr/bin/env python3
"""Checks that everything the build downloads is pinned to exact content.

A version tag can be moved to other content, so a tag alone isn't a pin. Required:
  - CMake (FetchContent_Declare, file(DOWNLOAD)): a URL has a URL_HASH / EXPECTED_HASH SHA256,
    a git repository a 40-digit commit as GIT_TAG.
  - GitHub workflows: an action is used at a 40-digit commit, `pip install` takes
    --require-hashes, and a step that downloads a file with Invoke-WebRequest or curl
    checks its SHA-256 (Get-FileHash, sha256sum).
  - .github/*requirements.txt: every line has a --hash=sha256.

Exit code 1 if anything isn't pinned.

    python3 tools/check_pins.py [folder]      (default: this repository)
"""

import pathlib
import re
import subprocess
import sys

SHA256 = r"[0-9a-fA-F]{64}\b"
COMMIT = r"[0-9a-f]{40}\b"


def check_cmake(text):
    """(line, problem) for each unpinned download in a CMake file."""
    code = re.sub(r"(?m)(^|\s)#.*$", lambda m: m.group(1), text)  # (the line count stays)
    for m in re.finditer(r"(FetchContent_Declare|ExternalProject_Add|file)\s*\(([^()]*)\)", code, re.I):
        kind, body = m.group(1).lower(), m.group(2)
        line, name = code.count("\n", 0, m.start()) + 1, (body.split() or ["?"])[0]
        if kind == "file":
            if re.match(r"\s*DOWNLOAD\b", body) and not re.search(r"EXPECTED_HASH\s+SHA256=" + SHA256, body):
                yield line, "file(DOWNLOAD) without EXPECTED_HASH SHA256=..."
        elif re.search(r"\bGIT_REPOSITORY\b", body):
            if not re.search(r"\bGIT_TAG\s+" + COMMIT, body):
                yield line, f"{name}: GIT_TAG isn't a commit (40 hex digits)"
        elif re.search(r"\bURL\b", body) and not re.search(r"\bURL_HASH\s+SHA256=" + SHA256, body):
            yield line, f"{name}: URL without URL_HASH SHA256=..."


def check_workflow(text):
    """(line, problem) for each unpinned download in a GitHub workflow."""
    lines = text.splitlines()
    starts = [i for i, s in enumerate(lines) if re.match(r"\s*- (name|uses|run|id|if):?", s)] + [len(lines)]
    for i, s in enumerate(lines):
        if s.lstrip().startswith("#"):
            continue
        uses = re.match(r"\s*(?:- )?uses:\s*([^\s#]+)", s)
        if uses and not uses.group(1).startswith("./") and not re.search("@" + COMMIT, uses.group(1)):
            yield i + 1, f"{uses.group(1)}: not at a commit (40 hex digits)"
        if re.search(r"\bpip3? install\b", s) and "--require-hashes" not in s:
            yield i + 1, "pip install without --require-hashes"
        if re.search(r"Invoke-WebRequest|\b(curl|wget)\s", s):
            begin = max([b for b in starts if b <= i], default=0)
            end = min(b for b in starts if b > i)
            if not re.search(r"Get-FileHash|sha256sum", "\n".join(lines[begin:end])):
                yield i + 1, "a download whose SHA-256 isn't checked"


def check_requirements(text):
    """(line, problem) for each package without a hash in a pip requirements file."""
    for i, s in enumerate(text.splitlines()):
        if s.strip() and not s.lstrip().startswith("#") and not re.search(r"==\S+.*--hash=sha256:" + SHA256, s):
            yield i + 1, f"{s.split()[0]}: no version with a --hash=sha256"


def files(root):
    """The repository's files: git's (with new ones), or all when `root` isn't a repository's top folder."""
    if (root / ".git").exists():
        out = subprocess.run(["git", "ls-files", "-co", "--exclude-standard"], cwd=root, capture_output=True, text=True, check=True)
        return [pathlib.PurePosixPath(f) for f in out.stdout.splitlines() if (root / f).is_file()]
    return [pathlib.PurePosixPath(p.relative_to(root).as_posix()) for p in root.rglob("*") if p.is_file()]


def main():
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).parent.parent).resolve()
    problems = 0
    for f in files(root):
        if f.name == "CMakeLists.txt" or f.suffix == ".cmake":
            check = check_cmake
        elif f.match(".github/workflows/*.yml") or f.match(".github/workflows/*.yaml"):
            check = check_workflow
        elif f.match(".github/*requirements.txt"):
            check = check_requirements
        else:
            continue
        for line, problem in check((root / f).read_text(encoding="utf-8")):
            print(f"{f}:{line}: {problem}")
            problems += 1
    print(f"{problems} unpinned download(s)" if problems else "pins OK")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
