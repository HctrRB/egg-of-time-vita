#!/usr/bin/env python3
"""Packages a clean, zero-game-code PlayStation Vita Builder Kit (.zip).

The resulting archive contains ONLY open-source/MIT runtime archives (libeggoftime_runtime.a,
libSDL3.a), runtime headers, recompiler scripts, ROM address configs (no game code/data),
LiveArea assets, and a 1-click VPK builder script (build_vpk.py / Build_VPK.bat / build_vpk.sh).
"""
from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import zipfile

SCE_STUBS = [
    "-lSceGxm_stub",
    "-lSceDisplay_stub",
    "-lSceKernelDmacMgr_stub",
    "-lScePower_stub",
    "-lSceCommonDialog_stub",
    "-lSceCtrl_stub",
    "-lSceTouch_stub",
    "-lSceAudio_stub",
    "-lSceAudioIn_stub",
    "-lm",
]

BUILD_VPK_PY = r'''#!/usr/bin/env python3
"""Egg of Time — PlayStation Vita 1-Click VPK Builder.

Builds eggoftime.vpk from your own unmodified Chrono Trigger (Nintendo DS) ROM dump
using the precompiled Vita runtime + SDL3 included in this kit (no CMake/Ninja/SDL3 build needed).
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
import time

KNOWN_ROMS = {
    "a6c69d789a6f2e31b27fba950423bea3c2f30a37": ("Europe", "YQUP"),
    "11f9e8204e484eab42181b210c9f214584be75bf": ("USA", "YQUE"),
    "afc91a3f1f6c1bd02845b76416239e4dabfae19f": ("Japan", "YQUJ"),
}

SCE_STUBS = [
    "-lSceGxm_stub",
    "-lSceDisplay_stub",
    "-lSceKernelDmacMgr_stub",
    "-lScePower_stub",
    "-lSceCommonDialog_stub",
    "-lSceCtrl_stub",
    "-lSceTouch_stub",
    "-lSceAudio_stub",
    "-lSceAudioIn_stub",
    "-lm",
]


def find_vitasdk_bin() -> pathlib.Path:
    candidates = []
    if os.environ.get("VITASDK"):
        candidates.append(pathlib.Path(os.environ["VITASDK"]) / "bin")
    candidates.extend([
        pathlib.Path("C:/vitasdk/bin"),
        pathlib.Path("/usr/local/vitasdk/bin"),
        pathlib.Path.home() / "vitasdk" / "bin",
    ])
    for cand in candidates:
        gcc = cand / ("arm-vita-eabi-gcc.exe" if os.name == "nt" else "arm-vita-eabi-gcc")
        if gcc.is_file():
            return cand
    found = shutil.which("arm-vita-eabi-gcc")
    if found:
        return pathlib.Path(found).parent
    raise SystemExit(
        "ERROR: VitaSDK not found. Install VitaSDK (https://vitasdk.org/) and set VITASDK in your environment."
    )


def find_dsd(kit_dir: pathlib.Path) -> pathlib.Path:
    names = ["dsd.exe", "dsd"] if os.name == "nt" else ["dsd"]
    for base in [kit_dir, kit_dir / "tools" / "dsd"]:
        for name in names:
            p = base / name
            if p.is_file():
                return p
    found = shutil.which("dsd")
    if found:
        return pathlib.Path(found)
    raise SystemExit(
        "ERROR: ds-decomp (dsd v0.12.1) not found.\n"
        "Download dsd v0.12.1 from https://github.com/AetiasHax/ds-decomp/releases\n"
        "and place dsd.exe (or dsd) in this folder or on your PATH."
    )


def sha1_file(path: pathlib.Path) -> str:
    h = hashlib.sha1()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd: list[str], cwd: pathlib.Path | None = None) -> None:
    res = subprocess.run(cmd, cwd=str(cwd) if cwd else None)
    if res.returncode != 0:
        raise SystemExit(f"Command failed (exit {res.returncode}): {' '.join(cmd)}")


def tool_path(vitasdk_bin: pathlib.Path, name: str) -> str:
    ext = ".exe" if os.name == "nt" else ""
    return str(vitasdk_bin / f"{name}{ext}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build eggoftime.vpk from your Chrono Trigger DS ROM.")
    ap.add_argument("rom", help="Path to your unmodified Chrono Trigger (.nds) ROM dump")
    ap.add_argument("-o", "--output", default="eggoftime.vpk", help="Output VPK path (default: eggoftime.vpk)")
    ap.add_argument("-j", "--jobs", type=int, default=max(1, os.cpu_count() or 4), help="Parallel compile jobs")
    ap.add_argument("--work-dir", default="work", help="Working directory for extract/gen/obj (default: ./work)")
    args = ap.parse_args()

    t0 = time.time()
    kit_dir = pathlib.Path(__file__).resolve().parent
    rom_path = pathlib.Path(args.rom).resolve()
    out_vpk = pathlib.Path(args.output).resolve()
    work_dir = pathlib.Path(args.work_dir).resolve()

    if not rom_path.is_file():
        raise SystemExit(f"ERROR: ROM file not found: {rom_path}")

    print(f"[1/6] Checking ROM SHA-1: {rom_path.name} ...")
    digest = sha1_file(rom_path)
    if digest not in KNOWN_ROMS:
        raise SystemExit(
            f"ERROR: Unrecognized ROM SHA-1: {digest}\n"
            "Expected an unmodified Chrono Trigger DS dump:\n"
            "  Europe (YQUP): a6c69d789a6f2e31b27fba950423bea3c2f30a37\n"
            "  USA    (YQUE): 11f9e8204e484eab42181b210c9f214584be75bf\n"
            "  Japan  (YQUJ): afc91a3f1f6c1bd02845b76416239e4dabfae19f"
        )
    region, code = KNOWN_ROMS[digest]
    print(f"      Verified {region} ({code}) ROM.")

    vitasdk_bin = find_vitasdk_bin()
    dsd_bin = find_dsd(kit_dir)

    extract_dir = work_dir / f"extract-{code.lower()}"
    gen_dir = work_dir / "gen"
    obj_dir = work_dir / "obj"
    work_dir.mkdir(parents=True, exist_ok=True)
    obj_dir.mkdir(parents=True, exist_ok=True)

    print(f"[2/6] Extracting ROM with {dsd_bin.name} ...")
    if not (extract_dir / "config.yaml").is_file():
        run_cmd([str(dsd_bin), "rom", "extract", "--rom", str(rom_path), "--output-path", str(extract_dir)])
    else:
        print("      Reusing existing extraction.")

    print("[3/6] Translating ARM9/Thumb functions to C ...")
    run_cmd([
        sys.executable, "-I",
        str(kit_dir / "tools" / "recomp" / "recomp.py"),
        str(kit_dir),
        str(gen_dir),
        "--extract", str(extract_dir),
    ])

    gen_sources = sorted(gen_dir.glob("*.c"), key=lambda p: p.stat().st_size, reverse=True)
    if not gen_sources:
        raise SystemExit("ERROR: Recompiler produced no C source files.")

    gcc = tool_path(vitasdk_bin, "arm-vita-eabi-gcc")
    include_dir = kit_dir / "include"
    cflags = [
        "-std=c11", "-O2", "-DNDEBUG", "-w",
        "-mcpu=cortex-a9", "-mfpu=neon", "-mfloat-abi=hard",
        "-ffunction-sections", "-fdata-sections", "-fno-strict-aliasing", "-fwrapv",
        "-DRT_GAME_LIB", "-DEGG_SINGLE_SCREEN=1", "-DEGG_VITA=1",
        f"-I{include_dir}", f"-I{gen_dir}",
    ]

    print(f"[4/6] Compiling {len(gen_sources)} generated C files ({args.jobs} parallel jobs) ...", flush=True)
    obj_files: list[pathlib.Path] = []
    tasks: list[tuple[pathlib.Path, pathlib.Path]] = []
    for src in gen_sources:
        obj = obj_dir / f"{src.stem}.o"
        obj_files.append(obj)
        tasks.append((src, obj))

    def compile_one(pair: tuple[pathlib.Path, pathlib.Path]) -> None:
        src, obj = pair
        res = subprocess.run([gcc, *cflags, "-c", str(src), "-o", str(obj)])
        if res.returncode != 0:
            raise RuntimeError(f"Failed to compile {src.name}")

    done_count = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futs = [pool.submit(compile_one, t) for t in tasks]
        for fut in concurrent.futures.as_completed(futs):
            fut.result()
            done_count += 1
            if done_count % 5 == 0 or done_count == len(tasks):
                print(f"      Compiled {done_count}/{len(tasks)}", flush=True)

    print("[5/6] Linking with precompiled Vita runtime + SDL3 ...")
    elf_path = work_dir / "eggoftime.elf"
    velf_path = work_dir / "eggoftime.velf"
    self_path = work_dir / "eggoftime.self"
    sfo_path = work_dir / "param.sfo"

    link_cmd = [
        gcc, "-Wl,-q", "-O2", "-DNDEBUG",
        "-Wl,-z,nocopyreloc", "-Wl,--gc-sections",
        "-u", "main",
        "-o", str(elf_path),
        "-Wl,--start-group",
        *[str(o) for o in obj_files],
        str(kit_dir / "lib" / "libeggoftime_runtime.a"),
        str(kit_dir / "lib" / "libSDL3.a"),
        "-Wl,--end-group",
        *SCE_STUBS,
    ]
    run_cmd(link_cmd)

    print("[6/6] Packaging PlayStation Vita VPK (EGGT00001) ...")
    run_cmd([tool_path(vitasdk_bin, "vita-elf-create"), str(elf_path), str(velf_path)])
    run_cmd([tool_path(vitasdk_bin, "vita-make-fself"), "-c", "-s", str(velf_path), str(self_path)])
    run_cmd([
        tool_path(vitasdk_bin, "vita-mksfoex"),
        "-d", "ATTRIBUTE2=12",
        "-s", "APP_VER=01.00",
        "-s", "TITLE_ID=EGGT00001",
        "Egg of Time",
        str(sfo_path),
    ])

    sce_sys = kit_dir / "sce_sys"
    pack_cmd = [
        tool_path(vitasdk_bin, "vita-pack-vpk"),
        "-a", f"{sce_sys / 'icon0.png'}=sce_sys/icon0.png",
        "-a", f"{sce_sys / 'pic0.png'}=sce_sys/pic0.png",
        "-a", f"{sce_sys / 'livearea' / 'contents' / 'bg0.png'}=sce_sys/livearea/contents/bg0.png",
        "-a", f"{sce_sys / 'livearea' / 'contents' / 'startup.png'}=sce_sys/livearea/contents/startup.png",
        "-a", f"{sce_sys / 'livearea' / 'contents' / 'template.xml'}=sce_sys/livearea/contents/template.xml",
        "-s", str(sfo_path),
        "-b", str(self_path),
        str(out_vpk),
    ]
    run_cmd(pack_cmd)

    elapsed = time.time() - t0
    print(f"\nSUCCESS: Built {out_vpk} ({out_vpk.stat().st_size:,} bytes) in {elapsed:.1f}s")
    print("Next steps:")
    print(f"  1. Install {out_vpk.name} on your PS Vita via VitaShell.")
    print("  2. Copy your CT.nds dump to ux0:data/eggoftime/CT.nds.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
'''

BUILD_VPK_BAT = r'''@echo off
setlocal
if "%~1"=="" (
    echo Drag and drop your Chrono Trigger (.nds) ROM onto Build_VPK.bat
    echo or run: Build_VPK.bat "path\to\CT.nds"
    pause
    exit /b 1
)
python "%~dp0build_vpk.py" "%~1"
pause
'''

BUILD_VPK_SH = '''#!/usr/bin/env bash
set -euo pipefail
if [[ $# -lt 1 ]]; then
  echo "Usage: $0 path/to/CT.nds" >&2
  exit 1
fi
exec python3 "$(dirname "$0")/build_vpk.py" "$@"
'''

README_BUILDER = '''Egg of Time — PlayStation Vita Builder Kit
==========================================

This kit contains NO copyrighted game code, ROMs, or Steam data.
It bundles the precompiled PlayStation Vita runtime (libeggoftime_runtime.a),
static SDL3 3.4.18 (libSDL3.a), LiveArea assets, and the recompiler so you can
build your own eggoftime.vpk quickly without running CMake or compiling SDL3.

Requirements
------------
- VitaSDK (https://vitasdk.org/) with VITASDK set or arm-vita-eabi-gcc on PATH
- Python 3 with Capstone (`pip install capstone`)
- ds-decomp (dsd v0.12.1) in this folder or on PATH:
  https://github.com/AetiasHax/ds-decomp/releases
- Your own unmodified Chrono Trigger (Nintendo DS) ROM dump:
  * Europe (YQUP): SHA-1 a6c69d789a6f2e31b27fba950423bea3c2f30a37
  * USA    (YQUE): SHA-1 11f9e8204e484eab42181b210c9f214584be75bf
  * Japan  (YQUJ): SHA-1 afc91a3f1f6c1bd02845b76416239e4dabfae19f

Usage
-----
Windows:
  Drag and drop your CT.nds ROM onto Build_VPK.bat
  (or run: python build_vpk.py path\\to\\CT.nds)

Linux / macOS:
  ./build_vpk.sh path/to/CT.nds

Install on PS Vita
------------------
1. Install eggoftime.vpk via VitaShell.
2. Copy your CT.nds ROM to ux0:data/eggoftime/CT.nds.
3. Optional: trim your own Steam copy's resources.bin using tools/pack_steam_langs.py
   (or the browser tool at https://hctrrb.github.io/egg-of-time-vita/) and copy it
   to ux0:data/eggoftime/resources.bin for all 9 languages.
'''


def parse_runtime_sources(cmake_path: pathlib.Path) -> list[str]:
    text = cmake_path.read_text(encoding="utf-8")
    m = re.search(r"set\(RUNTIME_SOURCES\s+(.*?)\)", text, re.S)
    if not m:
        raise SystemExit("ERROR: Could not parse RUNTIME_SOURCES from CMakeLists.txt")
    return [tok for tok in m.group(1).split() if tok.endswith(".c")]


def find_vitasdk_tool(name: str) -> str:
    ext = ".exe" if os.name == "nt" else ""
    for cand in [os.environ.get("VITASDK", ""), "C:/vitasdk", "/usr/local/vitasdk"]:
        if cand:
            p = pathlib.Path(cand) / "bin" / f"{name}{ext}"
            if p.is_file():
                return str(p)
    found = shutil.which(name)
    if found:
        return found
    raise SystemExit(f"ERROR: Could not locate {name}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Package EggOfTime-Vita-Builder-<version>.zip")
    ap.add_argument("--version", default="v0.4", help="Release version label (e.g. v0.4)")
    ap.add_argument("--build-dir", default="build-vita", help="Completed Vita CMake build directory")
    ap.add_argument("--out-dir", default="dist-builder", help="Output directory for zip and checksums")
    args = ap.parse_args()

    repo = pathlib.Path(__file__).resolve().parent.parent
    build_dir = (repo / args.build_dir).resolve()
    out_dir = pathlib.Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    runtime_sources = parse_runtime_sources(repo / "CMakeLists.txt")
    obj_root = build_dir / "CMakeFiles" / "eggoftime.dir"
    runtime_objs = []
    for rel in runtime_sources:
        obj = obj_root / f"{rel}.obj"
        if not obj.is_file():
            obj = obj_root / f"{rel}.o"
        if not obj.is_file():
            raise SystemExit(f"ERROR: Missing compiled runtime object for {rel}: {obj}")
        runtime_objs.append(obj)

    sdl3_lib = build_dir / "_deps" / "sdl3-build" / "libSDL3.a"
    if not sdl3_lib.is_file():
        raise SystemExit(f"ERROR: Missing static libSDL3.a: {sdl3_lib}")

    ar_bin = find_vitasdk_tool("arm-vita-eabi-ar")
    strip_bin = find_vitasdk_tool("arm-vita-eabi-strip")
    nm_bin = find_vitasdk_tool("arm-vita-eabi-nm")

    with tempfile.TemporaryDirectory() as tmp:
        stage = pathlib.Path(tmp) / f"EggOfTime-Vita-Builder-{args.version}"
        (stage / "lib").mkdir(parents=True)
        (stage / "include").mkdir(parents=True)

        # Archive strictly the 51 Vita runtime object files (zero egg_vita_game objects)
        rt_archive = stage / "lib" / "libeggoftime_runtime.a"
        subprocess.run([ar_bin, "rcs", str(rt_archive), *[str(o) for o in runtime_objs]], check=True)
        subprocess.run([strip_bin, "--strip-debug", str(rt_archive)], check=True)

        # Audit archive to ensure zero recompiled game functions slipped in
        nm_out = subprocess.check_output([nm_bin, "--defined-only", str(rt_archive)], text=True)
        if re.search(r"\bfunc_(main|itcm|ov\d{3})_[0-9a-f]{8}\b", nm_out):
            raise SystemExit("ABORT: Recompiled game symbols detected in libeggoftime_runtime.a!")

        # Copy and strip debug info from static SDL3
        dst_sdl = stage / "lib" / "libSDL3.a"
        shutil.copy2(sdl3_lib, dst_sdl)
        subprocess.run([strip_bin, "--strip-debug", str(dst_sdl)], check=True)

        # Copy runtime headers (including runtime/third_party headers)
        for hdr in (repo / "runtime").rglob("*.h"):
            rel = hdr.relative_to(repo / "runtime")
            dst = stage / "include" / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(hdr, dst)

        # Copy config/ (ROM symbol/reloc metadata, zero game code/data)
        shutil.copytree(repo / "config", stage / "config")

        # Copy recompiler scripts and steam text trimmer
        (stage / "tools").mkdir(parents=True, exist_ok=True)
        shutil.copytree(
            repo / "tools" / "recomp",
            stage / "tools" / "recomp",
            ignore=shutil.ignore_patterns("__pycache__", "*.pyc"),
        )
        shutil.copy2(repo / "tools" / "pack_steam_langs.py", stage / "tools" / "pack_steam_langs.py")

        # Copy LiveArea assets and licenses
        shutil.copytree(repo / "res" / "vita" / "sce_sys", stage / "sce_sys")
        shutil.copy2(repo / "LICENSE.md", stage / "LICENSE.md")
        if (repo / "res" / "licenses").is_dir():
            shutil.copytree(repo / "res" / "licenses", stage / "licenses")

        # Write 1-click builder scripts and readme
        (stage / "build_vpk.py").write_text(BUILD_VPK_PY, encoding="utf-8", newline="\n")
        (stage / "Build_VPK.bat").write_text(BUILD_VPK_BAT, encoding="utf-8", newline="\r\n")
        (stage / "build_vpk.sh").write_text(BUILD_VPK_SH, encoding="utf-8", newline="\n")
        (stage / "README-Builder.txt").write_text(README_BUILDER, encoding="utf-8", newline="\n")

        zip_name = f"EggOfTime-Vita-Builder-{args.version}.zip"
        zip_path = out_dir / zip_name
        with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            for item in sorted(stage.rglob("*")):
                if item.is_file():
                    arcname = item.relative_to(stage.parent).as_posix()
                    zf.write(item, arcname)

    sha256 = hashlib.sha256(zip_path.read_bytes()).hexdigest()
    (out_dir / "SHA256SUMS.txt").write_text(f"{sha256}  {zip_name}\n", encoding="utf-8", newline="\n")
    print(f"Packaged {zip_path} ({zip_path.stat().st_size:,} bytes)")
    print(f"SHA-256: {sha256}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
