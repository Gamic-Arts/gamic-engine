#!/usr/bin/env python3
"""Code style checks for the engine and for game repos (docs/CONVENTIONS.md).

  tools/lint.py                      check format, naming/readability and file length; exit 1 on any finding
  tools/lint.py --fix                rewrite files with clang-format first (naming issues still need a person)
  tools/lint.py format|tidy|length   run one check only
  tools/lint.py --root DIR --build DIR --paths src include    lint a game repo (gamic_add_game_tests does this)

The rules live in the engine's .clang-format and .clang-tidy, so a game repo is held to the same style as the
engine. Needs LLVM's clang-format and clang-tidy: `brew install llvm` (macOS) or your distro's clang-tools.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys

ENGINE_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE_EXTENSIONS = (".cpp", ".h", ".hpp", ".mm")
MAX_FILE_LINES = 800
LLVM_DIRS = ["/opt/homebrew/opt/llvm/bin", "/usr/local/opt/llvm/bin", "/usr/lib/llvm/bin"]


def find_tool(name):
    """The path of an LLVM tool: on PATH, else in a Homebrew LLVM install; exits with a hint when missing."""
    found = shutil.which(name)
    if found:
        return found
    for directory in LLVM_DIRS:
        candidate = os.path.join(directory, name)
        if os.path.exists(candidate):
            return candidate
    sys.exit(f"lint: {name} not found on PATH or in {', '.join(LLVM_DIRS)}. Install LLVM: `brew install llvm`.")


def source_files(root, paths):
    """Tracked C++/Objective-C++ files under root/paths (the engine submodule `gamic/` is never included)."""
    listed = subprocess.run(["git", "-C", root, "ls-files", "--", *paths], capture_output=True, text=True,
                            check=True).stdout.splitlines()
    return [os.path.join(root, name) for name in listed
            if name.endswith(SOURCE_EXTENSIONS) and not name.startswith("gamic/")]


def check_format(files, fix):
    """clang-format with the engine's .clang-format. Returns the files that are not formatted."""
    clang_format = find_tool("clang-format")
    style = "--style=file:" + os.path.join(ENGINE_ROOT, ".clang-format")
    if fix:
        subprocess.run([clang_format, "-i", style, *files], check=True)
        return []
    unformatted = []
    for path in files:
        result = subprocess.run([clang_format, "--dry-run", "--Werror", style, path], capture_output=True, text=True)
        if result.returncode != 0:
            unformatted.append(path)
    for path in unformatted:
        print(f"{path}: not formatted (run tools/lint.py --fix)")
    return unformatted


def check_tidy(root, build_dir, files):
    """clang-tidy with the engine's .clang-tidy over the files in the build's compile_commands.json.
    Returns the number of distinct findings."""
    database = os.path.join(build_dir, "compile_commands.json")
    if not os.path.exists(database):
        sys.exit(f"lint: {database} not found. Configure the build first (cmake --preset dev).")
    run_tidy = find_tool("run-clang-tidy")
    tidy = find_tool("clang-tidy")
    sources = [path for path in files if not path.endswith((".h", ".hpp"))]
    # LLVM regexes are POSIX: escape only the special characters (not spaces), no lookahead
    root_pattern = re.sub(r"([.^$*+?()\[\]{}|\\])", r"\\\1", os.path.realpath(root))
    result = subprocess.run([sys.executable, run_tidy, "-p", build_dir, "-clang-tidy-binary", tidy, "-quiet",
                             "-config-file", os.path.join(ENGINE_ROOT, ".clang-tidy"),
                             "-header-filter", "^" + root_pattern + "/",
                             "-exclude-header-filter", "^" + root_pattern + "/(gamic|build)/",
                             "-j", str(os.cpu_count() or 4),
                             *[re.sub(r"([.^$*+?()\[\]{}|\\])", r"\\\1", os.path.realpath(path))
                               for path in sources]],
                            capture_output=True, text=True)
    findings = sorted(set(line for line in result.stdout.splitlines()
                          if re.match(r"^/.*:\d+:\d+: (error|warning): ", line)))
    for line in findings:
        print(line)
    return len(findings)


def check_length(files):
    """Files longer than MAX_FILE_LINES. Returns how many."""
    too_long = 0
    for path in files:
        with open(path, encoding="utf-8", errors="replace") as handle:
            count = sum(1 for _ in handle)
        if count > MAX_FILE_LINES:
            print(f"{path}: {count} lines (limit {MAX_FILE_LINES}: split it by responsibility)")
            too_long += 1
    return too_long


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("check", nargs="?", choices=["all", "format", "tidy", "length"], default="all")
    parser.add_argument("--root", default=ENGINE_ROOT, help="repository to lint (default: the engine)")
    parser.add_argument("--build", help="build directory with compile_commands.json (default: ROOT/build/dev)")
    parser.add_argument("--paths", nargs="+", default=["engine", "games", "tests"], help="folders under ROOT")
    parser.add_argument("--fix", action="store_true", help="apply clang-format before checking")
    args = parser.parse_args()

    root = os.path.realpath(args.root)
    build_dir = args.build or os.path.join(root, "build", "dev")
    files = source_files(root, args.paths)
    failures = 0
    if args.check in ("all", "format"):
        failures += len(check_format(files, args.fix))
    if args.check in ("all", "length"):
        failures += check_length(files)
    if args.check in ("all", "tidy"):
        failures += check_tidy(root, build_dir, files)
    print(f"lint: {failures} finding(s) in {len(files)} files" if failures else f"lint: {len(files)} files clean")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
