#!/usr/bin/env python3
"""Rename local variables and parameters exactly, the way a compiler sees them (libclang).

  tools/rename.py renames.json [--build build/dev]

renames.json is a list of {"file": "engine/src/x.cpp", "line": 12, "old": "e", "new": "entity"}: the variable or
parameter named `old` declared on that line is renamed, with every reference to it (and nothing else that happens
to share the name). A rename is refused when `new` already appears inside the declaration's function, where it
could shadow or be shadowed by another name; pick another name or rename that one first.

Used for the naming pass in docs/CONVENTIONS.md. Needs LLVM's Python bindings (brew install llvm).
"""

import argparse
import glob
import json
import os
import shlex
import sys
from collections import defaultdict

for candidate in sorted(glob.glob("/opt/homebrew/opt/llvm/lib/python3*/site-packages")):
    sys.path.insert(0, candidate)
from clang import cindex  # noqa: E402

for library in ("/opt/homebrew/opt/llvm/lib/libclang.dylib", "/usr/local/opt/llvm/lib/libclang.dylib"):
    if os.path.exists(library):
        cindex.Config.set_library_file(library)
        break

DECL_KINDS = {cindex.CursorKind.VAR_DECL, cindex.CursorKind.PARM_DECL}
FUNCTION_KINDS = {cindex.CursorKind.FUNCTION_DECL, cindex.CursorKind.CXX_METHOD, cindex.CursorKind.CONSTRUCTOR,
                  cindex.CursorKind.DESTRUCTOR, cindex.CursorKind.LAMBDA_EXPR, cindex.CursorKind.FUNCTION_TEMPLATE,
                  cindex.CursorKind.CONVERSION_FUNCTION, cindex.CursorKind.OBJC_INSTANCE_METHOD_DECL,
                  cindex.CursorKind.OBJC_CLASS_METHOD_DECL}


def load_database(build_dir):
    """file path -> compiler arguments, from compile_commands.json."""
    with open(os.path.join(build_dir, "compile_commands.json")) as handle:
        entries = json.load(handle)
    database = {}
    for entry in entries:
        args = entry.get("arguments") or shlex.split(entry["command"])
        cleaned = []
        skip = False
        for arg in args[1:]:
            if skip:
                skip = False
                continue
            if arg in ("-o", "-c", "-MF", "-MT", "-MQ"):
                skip = arg != "-c"
                continue
            if arg == entry["file"] or arg.endswith(os.path.basename(entry["file"])) and os.path.exists(arg):
                continue
            cleaned.append(arg)
        path = os.path.realpath(os.path.join(entry["directory"], entry["file"]))
        database[path] = (cleaned, entry["directory"])
    return database


def unit_for(path, database):
    """The translation unit to parse for path: itself, or for a header a source file that includes it."""
    if path in database:
        return path
    name = os.path.basename(path)
    for source in database:
        try:
            with open(source, encoding="utf-8", errors="replace") as handle:
                if f'{name}"' in handle.read() or f"{name}>" in handle.read():
                    return source
        except OSError:
            continue
    for source in database:   # a header included only through another header: any unit of the same folder
        if os.path.dirname(source) == os.path.dirname(path):
            return source
    sys.exit(f"rename: no translation unit in compile_commands.json includes {path}")


def enclosing_function(cursor):
    parent = cursor.semantic_parent
    while parent is not None and parent.kind not in FUNCTION_KINDS:
        if parent.kind == cindex.CursorKind.TRANSLATION_UNIT:
            return None
        parent = parent.semantic_parent
    return parent


def plan_unit(source, requests, database, index):
    """The edits (file, offset, old, new) for the requests whose declarations this unit sees."""
    args, directory = database[source]
    old_cwd = os.getcwd()
    os.chdir(directory)
    try:
        unit = index.parse(source, args=args, options=cindex.TranslationUnit.PARSE_DETAILED_PROCESSING_RECORD)
    finally:
        os.chdir(old_cwd)
    wanted = {(os.path.realpath(r["path"]), r["line"], r["old"]): r for r in requests}
    found = {}
    for cursor in unit.cursor.walk_preorder():
        if cursor.kind not in DECL_KINDS or cursor.location.file is None:
            continue
        key = (os.path.realpath(cursor.location.file.name), cursor.location.line, cursor.spelling)
        if key in wanted and key not in found:
            found[key] = cursor
    edits = []
    errors = []
    for key, request in wanted.items():
        decl = found.get(key)
        if decl is None:
            errors.append(f"{request['file']}:{request['line']}: no variable or parameter '{request['old']}' here")
            continue
        usr = decl.get_usr()
        function = enclosing_function(decl)
        scope = function.extent if function is not None else decl.extent
        clash = [token for token in unit.get_tokens(extent=scope) if token.spelling == request["new"]]
        if clash:
            line = clash[0].location.line
            errors.append(f"{request['file']}:{request['line']}: '{request['new']}' is already used in this "
                          f"function (line {line}); pick another name for '{request['old']}'")
            continue
        targets = [decl]
        for cursor in (function.walk_preorder() if function is not None else [decl]):
            referenced = cursor.referenced
            if cursor != decl and referenced is not None and referenced.get_usr() == usr \
                    and cursor.spelling == request["old"]:
                targets.append(cursor)
        for target in targets:
            location = target.location
            if target.kind == cindex.CursorKind.MEMBER_REF_EXPR or location.file is None:
                continue
            edits.append((os.path.realpath(location.file.name), location.offset, request["old"], request["new"]))
    return edits, errors


def apply_edits(edits):
    by_file = defaultdict(set)
    for path, offset, old, new in edits:
        by_file[path].add((offset, old, new))
    for path, items in by_file.items():
        with open(path, "rb") as handle:
            data = bytearray(handle.read())
        for offset, old, new in sorted(items, reverse=True):
            if data[offset:offset + len(old)].decode() != old:
                sys.exit(f"rename: {path} offset {offset} does not read '{old}'; nothing written for this file")
            data[offset:offset + len(old)] = new.encode()
        with open(path, "wb") as handle:
            handle.write(data)
    return len(by_file)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("renames", help="JSON list of {file, line, old, new}")
    parser.add_argument("--build", default="build/dev", help="build directory with compile_commands.json")
    parser.add_argument("--root", default=".", help="folder the `file` paths are relative to")
    args = parser.parse_args()
    with open(args.renames) as handle:
        requests = json.load(handle)
    database = load_database(args.build)
    by_unit = defaultdict(list)
    for request in requests:
        request["path"] = os.path.realpath(os.path.join(args.root, request["file"]))
        by_unit[unit_for(request["path"], database)].append(request)
    index = cindex.Index.create()
    all_edits = []
    all_errors = []
    for source, unit_requests in by_unit.items():
        edits, errors = plan_unit(source, unit_requests, database, index)
        all_edits += edits
        all_errors += errors
    for error in all_errors:
        print(error)
    if all_errors:
        print(f"rename: {len(all_errors)} refused; nothing written")
        return 1
    files = apply_edits(all_edits)
    print(f"rename: {len(requests)} names, {len(set(all_edits))} places in {files} files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
