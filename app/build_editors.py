"""Build Studio's Windows editor dependencies with the selected Slate toolchain."""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import tarfile
import tempfile
from pathlib import Path
from urllib.request import urlopen


ROOT = Path(__file__).resolve().parents[1]


def restore_source(workspace, name, source):
    archive = workspace / (name + ".tar.gz")
    with urlopen(source["url"], timeout=60) as response, archive.open("wb") as stream:
        shutil.copyfileobj(response, stream)
    with archive.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != source["sha256"]:
            raise ValueError(f"{name} archive SHA-256 differs from app/editor-sources.json")
    with tarfile.open(archive, "r:gz") as package:
        roots = {Path(member.name).parts[0] for member in package.getmembers()}
        archive_root, = roots
        package.extractall(workspace, filter="data")
    checkout = workspace / name
    (workspace / archive_root).rename(checkout)
    return checkout


def editor_module(name, files, includes, resource, driver, arch, system_libraries,
                  module_definition=None):
    msvc = driver == "msvc"
    compiled_resource = "$builddir/" + name + (".res" if msvc else ".o")
    resource_tool = "msvc-rc" if msvc else "windres-" + arch
    resource_args = (
        ["/nologo", "/fo", compiled_resource, resource]
        if msvc else ["--output-format=coff", "-i", resource, "-o", compiled_resource]
    )
    link_flags = []
    if not msvc:
        link_flags.append("-static")
    elif module_definition is not None:
        link_flags.append("/DEF:" + module_definition.as_posix())
    return {
        "kind": "shared",
        "outputPrefix": "",
        "sources": {"files": sorted(files)},
        "private": {
            "includeDirs": includes,
            "defines": {"NDEBUG": None, "_USRDLL": None},
            "libs": [compiled_resource, *system_libraries],
            "linkFlags": link_flags,
        },
        "preTasks": [{
            "name": "version_resource",
            "tool": resource_tool,
            "inputs": [resource],
            "outputs": [compiled_resource],
            "args": resource_args,
        }],
    }


def prepare_project(workspace, driver, arch):
    slates = workspace / "slates"
    shutil.copytree(ROOT / "slates/templates", slates / "templates")
    platforms = json.loads((ROOT / "slates/Platforms.json").read_bytes())
    if driver == "llvm-mingw":
        # The editor DLLs link the compiler runtime statically.
        del platforms["toolchains"]["llvm-mingw-" + arch]["runtimeBins"]
    (slates / "Platforms.json").write_text(json.dumps(platforms), encoding="utf-8")
    shutil.copyfile(ROOT / "slates/Tools.json", slates / "Tools.json")
    source_locks = json.loads((ROOT / "app/editor-sources.json").read_bytes())
    scintilla = restore_source(workspace, "scintilla", source_locks["scintilla"])
    lexilla = restore_source(workspace, "lexilla", source_locks["lexilla"])
    if driver == "llvm-mingw":
        for filename in ("ListBox.cxx", "SurfaceD2D.cxx"):
            source = scintilla / "win32" / filename
            original = source.read_bytes()
            anchor = b"#include <string_view>"
            if original.count(anchor) != 1:
                raise ValueError(f"{filename}: expected one Scintilla string include anchor")
            newline = b"\r\n" if b"\r\n" in original else b"\n"
            source.write_bytes(original.replace(anchor, b"#include <string>" + newline + anchor))

    scintilla_sources = list(scintilla.glob("src/*.cxx"))
    scintilla_sources.extend(scintilla / "win32" / name for name in (
        "HanjaDic.cxx", "ListBox.cxx", "PlatWin.cxx", "ScintillaDLL.cxx",
        "ScintillaWin.cxx", "SurfaceD2D.cxx", "SurfaceGDI.cxx",
    ))
    lexilla_sources = [
        lexilla / "src/Lexilla.cxx", *lexilla.glob("lexers/Lex*.cxx"),
        *lexilla.glob("lexlib/*.cxx"),
    ]
    graph = {
        "targets": {
            "Scintilla": editor_module(
                "Scintilla", [path.relative_to(workspace).as_posix() for path in scintilla_sources],
                ["scintilla/include", "scintilla/src", "scintilla/win32"],
                "$root/scintilla/win32/ScintRes.rc", driver, arch,
                ["gdi32", "user32", "imm32", "ole32", "uuid", "oleaut32", "advapi32"],
            ),
            "Lexilla": editor_module(
                "Lexilla", [path.relative_to(workspace).as_posix() for path in lexilla_sources],
                ["lexilla/include", "lexilla/lexlib", "scintilla/include"],
                "$root/lexilla/src/LexillaVersion.rc", driver, arch, [],
                module_definition=lexilla / "src/Lexilla.def",
            ),
        },
    }
    (workspace / "module.json").write_text(json.dumps(graph), encoding="utf-8")
    preset = {
        "config": "release", "cxxStd": "c++17", "tests": False,
        "templateDir": "slates/templates", "compilePoolDepth": 8,
        "options": {"optimization": "speed"},
    }
    if driver == "msvc":
        preset["vsDevCmd"] = "${envPath:VSDEVCMD_BAT}"
    config = {
        "include": ["slates/Platforms.json", "slates/Tools.json"],
        "env": ["LLVM_MINGW_ROOT", "VSDEVCMD_BAT", "VCPKG_INSTALLED_DIR",
                "TURBODB_MSVC_VCPKG_INSTALLED_DIR"],
        "modules": ["."],
        "presets": {"release": preset},
    }
    (workspace / "slate.json").write_text(json.dumps(config), encoding="utf-8")


def stage_editors(workspace, destination):
    for name, binary in (("scintilla", "Scintilla.dll"), ("lexilla", "Lexilla.dll")):
        source = workspace / name
        binary_dir = destination / "bin"
        binary_dir.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(workspace / "out/bin" / binary, binary_dir / binary)
        shutil.copytree(source / "include", destination / "include" / name, dirs_exist_ok=True)
        licenses = destination / "licenses" / name
        licenses.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / "License.txt", licenses / "copyright")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("driver", choices=["llvm-mingw", "msvc"])
    parser.add_argument("arch", choices=["x64", "arm64"])
    parser.add_argument("compiler_location")
    parser.add_argument("vcpkg_root")
    args = parser.parse_args()
    environment = os.environ.copy()
    if args.driver == "msvc":
        environment["VSDEVCMD_BAT"] = args.compiler_location
        environment["TURBODB_MSVC_VCPKG_INSTALLED_DIR"] = args.vcpkg_root
    else:
        environment["LLVM_MINGW_ROOT"] = args.compiler_location
        environment["VCPKG_INSTALLED_DIR"] = args.vcpkg_root
    destination = args.destination.resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="editor-build-", dir=destination.parent) as workdir:
        workspace = Path(workdir)
        prepare_project(workspace, args.driver, args.arch)
        subprocess.run(
            ["slate", "build", "--preset", "release", "--platform", "windows-" + args.arch,
             "--compiler", args.driver, "--build-dir", "out"],
            cwd=workspace, env=environment, check=True,
        )
        stage_editors(workspace, destination)


if __name__ == "__main__":
    main()
