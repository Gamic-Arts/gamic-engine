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
import re
import shlex
import subprocess
import sys
from collections import defaultdict

for candidate in sorted(glob.glob("/opt/homebrew/opt/llvm/lib/python3*/site-packages")):
    sys.path.insert(0, candidate)
from clang import cindex  # noqa: E402
from ctypes import byref, c_uint  # noqa: E402

for library in ("/opt/homebrew/opt/llvm/lib/libclang.dylib", "/usr/local/opt/llvm/lib/libclang.dylib"):
    if os.path.exists(library):
        cindex.Config.set_library_file(library)
        break

DECL_KINDS = {cindex.CursorKind.VAR_DECL, cindex.CursorKind.PARM_DECL}
FUNCTION_KINDS = {cindex.CursorKind.FUNCTION_DECL, cindex.CursorKind.CXX_METHOD, cindex.CursorKind.CONSTRUCTOR,
                  cindex.CursorKind.DESTRUCTOR, cindex.CursorKind.LAMBDA_EXPR, cindex.CursorKind.FUNCTION_TEMPLATE,
                  cindex.CursorKind.CONVERSION_FUNCTION, cindex.CursorKind.OBJC_INSTANCE_METHOD_DECL,
                  cindex.CursorKind.OBJC_CLASS_METHOD_DECL}


def resource_dir():
    """LLVM's builtin headers (stdarg.h, ...): libclang doesn't find them by itself."""
    for clang in ("/opt/homebrew/opt/llvm/bin/clang", "/usr/local/opt/llvm/bin/clang"):
        if os.path.exists(clang):
            return subprocess.run([clang, "-print-resource-dir"], capture_output=True, text=True).stdout.strip()
    return None


def load_database(build_dir):
    """file path -> compiler arguments, from compile_commands.json."""
    with open(os.path.join(build_dir, "compile_commands.json")) as handle:
        entries = json.load(handle)
    resources = resource_dir()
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
        if resources:
            cleaned += ["-resource-dir", resources]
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


def spelling_position(location):
    """(file, offset) where a location's text is written. For a name passed to a macro (GAMIC_INFO(..., c)) that
    is the argument, not the macro's name, which is what cursor.location reports."""
    file_handle = cindex.c_object_p()
    line, column, offset = c_uint(), c_uint(), c_uint()
    cindex.conf.lib.clang_getSpellingLocation(location, byref(file_handle), byref(line), byref(column),
                                              byref(offset))
    if not file_handle:
        return None, 0
    return os.path.realpath(cindex.File(file_handle).name), offset.value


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
    fatal = [d for d in unit.diagnostics if d.severity >= cindex.Diagnostic.Error]
    if fatal:
        return [], [f"{source}: libclang could not parse it ({fatal[0].location}: {fatal[0].spelling}); "
                    "nothing renamed there"]
    wanted = {(os.path.realpath(r["path"]), r["line"], r["old"]): r for r in requests}
    found = {}
    for cursor in unit.cursor.walk_preorder():
        # range-for loop variables are not visited as declarations: reach them through their references
        decl = cursor if cursor.kind in DECL_KINDS else cursor.referenced
        if decl is None or decl.kind not in DECL_KINDS or decl.location.file is None:
            continue
        key = (os.path.realpath(decl.location.file.name), decl.location.line, decl.spelling)
        if key in wanted and key not in found:
            found[key] = decl
    edits = []
    errors = []
    warnings = []
    for key, request in wanted.items():
        decl = found.get(key)
        if decl is None:
            errors.append(f"{request['file']}:{request['line']}: no variable or parameter '{request['old']}' here")
            continue
        usr = decl.get_usr()
        function = enclosing_function(decl)
        scope = function.extent if function is not None else decl.extent
        # a token after `.`, `->` or `::` names a member, which a local can't shadow; anything else could clash
        tokens = list(unit.get_tokens(extent=scope))
        clash = [token for index, token in enumerate(tokens) if token.spelling == request["new"]
                 and not (index > 0 and tokens[index - 1].spelling in (".", "->", "::"))]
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
        # the old name may still be used in code this build doesn't compile (#if TARGET_OS_IOS, __EMSCRIPTEN__):
        # those can't be renamed safely here, so say where they are
        covered = {spelling_position(target.location) for target in targets}
        if function is not None:
            start, end = scope.start.offset, scope.end.offset
            path = os.path.realpath(scope.start.file.name)
            with open(path, "rb") as handle:
                text = handle.read()[start:end].decode(errors="replace")
            for match in re.finditer(r"(?<![\w.>:])" + re.escape(request["old"]) + r"\b", text):
                if (path, start + match.start()) not in covered:
                    line = text[:match.start()].count("\n") + scope.start.line
                    warnings.append((path, start + match.start(),
                                     f"{os.path.relpath(path)}:{line}: '{request['old']}' left as is (in code this "
                                     "build doesn't compile, a comment, or a string?): check it by hand"))
        for target in targets:
            if target.kind == cindex.CursorKind.MEMBER_REF_EXPR:
                continue
            path, offset = spelling_position(target.location)
            if path is not None:
                edits.append((path, offset, request["old"], request["new"]))
    return edits, errors, warnings


def apply_edits(edits):
    """Checks every edit against the files first and writes nothing if any does not match (a reference written
    inside a macro's definition, say); then writes all of them."""
    by_file = defaultdict(set)
    for path, offset, old, new in edits:
        by_file[path].add((offset, old, new))
    contents = {}
    for path, items in by_file.items():
        with open(path, "rb") as handle:
            data = bytearray(handle.read())
        for offset, old, new in sorted(items, reverse=True):
            found = data[offset:offset + len(old)].decode(errors="replace")
            if found != old:
                line = data[:offset].count(b"\n") + 1
                sys.exit(f"rename: {path}:{line} reads '{found}', not '{old}' (a reference inside a macro "
                         f"definition?); nothing written")
            data[offset:offset + len(old)] = new.encode()
        contents[path] = data
    for path, data in contents.items():
        with open(path, "wb") as handle:
            handle.write(data)
    return len(contents)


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
    all_warnings = []
    for source, unit_requests in by_unit.items():
        edits, errors, warnings = plan_unit(source, unit_requests, database, index)
        all_edits += edits
        all_errors += errors
        all_warnings += warnings
    for error in all_errors:
        print(error)
    if all_errors:
        print(f"rename: {len(all_errors)} refused; nothing written")
        return 1
    files = apply_edits(all_edits)
    # another request in the same function (a second variable of the same name) may have renamed it
    renamed = {(path, offset) for path, offset, _, _ in all_edits}
    for message in sorted({message for path, offset, message in all_warnings if (path, offset) not in renamed}):
        print("warning: " + message)
    print(f"rename: {len(requests)} names, {len(set(all_edits))} places in {files} files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
