#!/usr/bin/env python3
"""Packages a clean, zero-game-code PlayStation Vita Portable Builder (.zip).

In --portable-win64 mode, bundles a 100% self-contained Windows x64 toolchain:
- Precompiled Vita runtime (libeggoftime_runtime.a) + static SDL3 3.4.18 (libSDL3.a)
- Runtime headers, recompiler scripts, ROM symbol/reloc configs, LiveArea assets
- Trimmed hard-float VitaSDK Windows x64 (C compiler, linker, SCE stubs, vita-* tools)
- Embedded Python 3.12 (win_amd64) + Capstone wheel
- ds-decomp (dsd v0.12.1) Windows binary
- Local browser GUI + CLI drag-and-drop (Build_VPK.bat / build_vpk.py)

Zero ROMs, zero recompiled game code, and zero copyrighted Steam assets are included.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

DSD_WIN_URL = "https://github.com/AetiasHax/ds-decomp/releases/download/v0.12.1/dsd-windows-x86_64.exe"
PY_EMBED_URL = "https://www.python.org/ftp/python/3.12.8/python-3.12.8-embed-amd64.zip"
VITASDK_SNAPSHOT_TAG = "sdk-snapshot-20261213.1005.1"
VITASDK_WIN_URL = (
    "https://github.com/vitasdk/autobuilds/releases/download/"
    "sdk-snapshot-20261213.1005.1/vitasdk-x86_64-w64-mingw32-2026-12-13_17-30-20.tar.bz2"
)
VITASDK_WIN_FALLBACK_URL = VITASDK_WIN_URL

VITASDK_KEEP_BINS = {
    "arm-vita-eabi-gcc.exe",
    "arm-vita-eabi-ld.exe",
    "arm-vita-eabi-as.exe",
    "arm-vita-eabi-ar.exe",
    "arm-vita-eabi-ranlib.exe",
    "arm-vita-eabi-strip.exe",
    "arm-vita-eabi-objcopy.exe",
    "vita-elf-create.exe",
    "vita-make-fself.exe",
    "vita-mksfoex.exe",
    "vita-pack-vpk.exe",
}

BUILD_VPK_PY = r'''#!/usr/bin/env python3
"""Egg of Time — PlayStation Vita Zero-Install VPK Builder.

Double-click Build_VPK.bat to open the local builder interface in your browser,
or drag-and-drop your CT.nds ROM onto Build_VPK.bat for direct CLI mode.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import http.server
import json
import os
import pathlib
import shutil
import socketserver
import subprocess
import sys
import threading
import time
import urllib.parse
import webbrowser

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

LOCAL_UI_HTML = r"""<!DOCTYPE html>
<html lang="es">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Egg of Time — PS Vita VPK Builder</title>
<style>
:root{--bg:#090d16;--card:#131c2e;--border:rgba(228,184,94,.3);--gold:#f3cb74;--teal:#2ec4d6;--text:#eef2f9;--muted:#9aa7bd;--ok:#3cd07d;--err:#ef6461}
*{box-sizing:border-box}
body{margin:0;min-height:100vh;background:radial-gradient(ellipse 80% 40% at 50% -10%,rgba(46,196,214,.14),transparent 65%),var(--bg);color:var(--text);font-family:system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;padding:24px 16px}
.wrap{max-width:780px;margin:0 auto}
h1{margin:0 0 6px;color:var(--gold);font-size:1.65rem}
.sub{margin:0 0 18px;color:var(--muted);font-size:.93rem}
.card{background:var(--card);border:1px solid var(--border);border-radius:14px;padding:18px;margin-bottom:14px}
.row{margin-bottom:14px}
.row:last-child{margin-bottom:0}
label{display:block;font-weight:700;font-size:.9rem;margin-bottom:6px;color:#fff5dd}
.hint{font-size:.81rem;color:var(--muted);margin-top:5px}
.input-group{display:flex;gap:8px}
input[type=text]{flex:1;background:#090e18;border:1px solid rgba(255,255,255,.14);border-radius:9px;padding:10px 12px;color:var(--text);font-family:Consolas,monospace;font-size:.86rem}
button{border:0;border-radius:9px;padding:10px 15px;font-weight:700;font-size:.88rem;cursor:pointer}
.btn-browse{background:#21304f;color:var(--text)}
.btn-browse:hover{background:#2a3d64}
.btn-build{background:linear-gradient(135deg,#f7d688,#e4b85e);color:#141008;font-size:.98rem;padding:12px 22px;width:100%}
.btn-build:disabled{opacity:.5;cursor:not-allowed}
.btn-open{background:linear-gradient(135deg,#3fd7e8,#24a9ba);color:#06171b;margin-top:10px;display:none}
.status{font-size:.88rem;font-weight:600;margin-bottom:8px;color:var(--teal)}
.status.ok{color:var(--ok)}
.status.err{color:var(--err)}
.bar{height:9px;border-radius:999px;background:rgba(255,255,255,.08);overflow:hidden;margin-bottom:12px}
.fill{height:100%;width:0%;background:linear-gradient(90deg,var(--teal),var(--gold));transition:width .2s}
pre{margin:0;height:240px;overflow:auto;background:#070b12;border:1px solid rgba(255,255,255,.08);border-radius:10px;padding:12px;font-family:Consolas,monospace;font-size:.8rem;line-height:1.45;color:#cfd9ea;white-space:pre-wrap}
.badge{display:inline-block;font-size:.75rem;padding:3px 9px;border-radius:999px;background:rgba(60,208,125,.14);border:1px solid rgba(60,208,125,.4);color:var(--ok);margin-bottom:10px}
</style>
</head>
<body>
<div class="wrap">
  <span class="badge">100% Portable · Sin instalar VitaSDK, Python ni dsd</span>
  <h1>Egg of Time — PlayStation Vita Builder</h1>
  <p class="sub">Crea tu <code>eggoftime.vpk</code> desde tu copia de Chrono Trigger (Nintendo DS). Todo ocurre en tu PC.</p>

  <div class="card">
    <div class="row">
      <label for="rom">1. ROM de Chrono Trigger DS (.nds) — obligatoria</label>
      <div class="input-group">
        <input id="rom" type="text" placeholder="Selecciona tu archivo CT.nds (Europa YQUP, USA YQUE o Japón YQUJ)">
        <button class="btn-browse" type="button" onclick="pick('rom')">Elegir .nds...</button>
      </div>
      <div id="rom-info" class="hint">Sin seleccionar.</div>
    </div>

    <div class="row">
      <label for="steam">2. Traducciones de Steam (resources.bin) — opcional (para Español y 8 idiomas más)</label>
      <div class="input-group">
        <input id="steam" type="text" placeholder="Opcional: ...\steamapps\common\Chrono Trigger\resources.bin (o el recortado de la web)">
        <button class="btn-browse" type="button" onclick="pick('steam')">Elegir .bin...</button>
      </div>
      <div class="hint">Puedes seleccionar el <code>resources.bin</code> completo de tu instalación de Steam o el recortado (~2,7 MiB). El builder extrae solo los 9 idiomas y los mete dentro de la VPK. Las fuentes de japonés, coreano y chino están incluidas. Su legibilidad sigue en pruebas, especialmente en textos pequeños.</div>
    </div>

    <div class="row">
      <label for="out">3. Archivo VPK de salida</label>
      <div class="input-group">
        <input id="out" type="text" value="eggoftime.vpk">
        <button class="btn-browse" type="button" onclick="pick('out')">Guardar en...</button>
      </div>
    </div>

    <div class="row">
      <button id="build-btn" class="btn-build" type="button" onclick="startBuild()">Crear eggoftime.vpk</button>
    </div>
  </div>

  <div class="card">
    <div id="status" class="status">Listo para compilar.</div>
    <div class="bar"><div id="fill" class="fill"></div></div>
    <pre id="log">Esperando selección de ROM...</pre>
    <button id="open-btn" class="btn-open" type="button" onclick="openFolder()">Abrir carpeta con eggoftime.vpk</button>
  </div>
</div>

<script>
let pollTimer = null;

async function pick(kind) {
  const res = await fetch('/api/pick?kind=' + encodeURIComponent(kind));
  const data = await res.json();
  if (!data.path) return;
  document.getElementById(kind).value = data.path;
  if (kind === 'rom') {
    const info = document.getElementById('rom-info');
    info.textContent = data.rom_info || data.path;
  }
}

async function startBuild() {
  const rom = document.getElementById('rom').value.trim();
  const steam = document.getElementById('steam').value.trim();
  const out = document.getElementById('out').value.trim() || 'eggoftime.vpk';
  if (!rom) {
    alert('Selecciona primero tu archivo ROM (.nds).');
    return;
  }
  document.getElementById('build-btn').disabled = true;
  document.getElementById('open-btn').style.display = 'none';
  const res = await fetch('/api/build', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({rom, steam, out})
  });
  const data = await res.json();
  if (!data.ok) {
    alert(data.error || 'No se pudo iniciar la compilación.');
    document.getElementById('build-btn').disabled = false;
    return;
  }
  pollStatus();
}

async function pollStatus() {
  const res = await fetch('/api/status');
  const s = await res.json();
  const st = document.getElementById('status');
  st.textContent = s.message;
  st.className = 'status' + (s.state === 'done' ? ' ok' : s.state === 'error' ? ' err' : '');
  document.getElementById('fill').style.width = s.progress + '%';
  const log = document.getElementById('log');
  log.textContent = s.logs.join('\n');
  log.scrollTop = log.scrollHeight;
  if (s.state === 'running') {
    pollTimer = setTimeout(pollStatus, 600);
  } else {
    document.getElementById('build-btn').disabled = false;
    if (s.state === 'done') {
      document.getElementById('open-btn').style.display = 'inline-block';
    }
  }
}

async function openFolder() {
  await fetch('/api/open-output', {method: 'POST'});
}
</script>
</body>
</html>
"""


def find_vitasdk_bin(kit_dir: pathlib.Path) -> pathlib.Path:
    ext = ".exe" if os.name == "nt" else ""
    candidates = [kit_dir / "vitasdk" / "bin"]
    if os.environ.get("VITASDK"):
        candidates.append(pathlib.Path(os.environ["VITASDK"]) / "bin")
    candidates.extend([
        pathlib.Path("C:/vitasdk/bin"),
        pathlib.Path("/usr/local/vitasdk/bin"),
        pathlib.Path.home() / "vitasdk" / "bin",
    ])
    for cand in candidates:
        if (cand / f"arm-vita-eabi-gcc{ext}").is_file():
            return cand
    found = shutil.which("arm-vita-eabi-gcc")
    if found:
        return pathlib.Path(found).parent
    raise RuntimeError(
        "VitaSDK not found inside kit (vitasdk/bin) or system PATH."
    )


def find_dsd(kit_dir: pathlib.Path) -> pathlib.Path:
    names = ["dsd.exe", "dsd"] if os.name == "nt" else ["dsd"]
    for base in [kit_dir / "tools" / "dsd", kit_dir]:
        for name in names:
            p = base / name
            if p.is_file():
                return p
    found = shutil.which("dsd")
    if found:
        return pathlib.Path(found)
    raise RuntimeError(
        "ds-decomp (dsd v0.12.1) not found inside kit (tools/dsd/dsd.exe) or PATH."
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


def run_cmd(cmd: list[str], cwd: pathlib.Path | None = None, env: dict[str, str] | None = None, log_fn=None) -> None:
    proc = subprocess.Popen(
        cmd,
        cwd=str(cwd) if cwd else None,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
    )
    assert proc.stdout is not None
    for line in proc.stdout:
        line = line.rstrip()
        if line and log_fn:
            log_fn(f"      {line}")
    rc = proc.wait()
    if rc != 0:
        raise RuntimeError(f"Command failed (exit {rc}): {' '.join(cmd)}")


def tool_path(vitasdk_bin: pathlib.Path, name: str) -> str:
    ext = ".exe" if os.name == "nt" else ""
    return str(vitasdk_bin / f"{name}{ext}")


def build_vpk(
    rom_path: pathlib.Path,
    out_vpk: pathlib.Path,
    work_dir: pathlib.Path,
    jobs: int,
    steam_resources: pathlib.Path | None = None,
    log_fn=None,
    progress_fn=None,
) -> pathlib.Path:
    def log(msg: str) -> None:
        if log_fn:
            log_fn(msg)
        else:
            print(msg, flush=True)

    def prog(pct: int, msg: str) -> None:
        if progress_fn:
            progress_fn(pct, msg)

    t0 = time.time()
    kit_dir = pathlib.Path(__file__).resolve().parent
    rom_path = rom_path.resolve()
    if not out_vpk.is_absolute():
        out_vpk = (kit_dir / out_vpk).resolve()
    work_dir = work_dir.resolve()

    if not rom_path.is_file():
        raise RuntimeError(f"ROM file not found: {rom_path}")

    prog(3, "Comprobando ROM SHA-1...")
    log(f"[1/6] Checking ROM SHA-1: {rom_path.name} ...")
    digest = sha1_file(rom_path)
    if digest not in KNOWN_ROMS:
        raise RuntimeError(
            f"Unrecognized ROM SHA-1: {digest}\n"
            "Expected an unmodified Chrono Trigger DS dump:\n"
            "  Europe (YQUP): a6c69d789a6f2e31b27fba950423bea3c2f30a37\n"
            "  USA    (YQUE): 11f9e8204e484eab42181b210c9f214584be75bf\n"
            "  Japan  (YQUJ): afc91a3f1f6c1bd02845b76416239e4dabfae19f"
        )
    region, code = KNOWN_ROMS[digest]
    log(f"      Verified {region} ({code}) ROM.")

    vitasdk_bin = find_vitasdk_bin(kit_dir)
    vitasdk_root = vitasdk_bin.parent
    dsd_bin = find_dsd(kit_dir)

    tool_env = os.environ.copy()
    tool_env["VITASDK"] = str(vitasdk_root)
    tool_env["PATH"] = str(vitasdk_bin) + os.pathsep + tool_env.get("PATH", "")

    extract_dir = work_dir / f"extract-{code.lower()}"
    gen_dir = work_dir / "gen"
    obj_dir = work_dir / "obj"
    work_dir.mkdir(parents=True, exist_ok=True)
    obj_dir.mkdir(parents=True, exist_ok=True)

    bundled_steam: pathlib.Path | None = None
    if steam_resources is not None:
        steam_resources = steam_resources.resolve()
        if not steam_resources.is_file():
            raise RuntimeError(f"Steam resources.bin not found: {steam_resources}")
        prog(8, "Preparando traducciones de Steam (9 idiomas)...")
        trimmed_out = work_dir / "resources.bin"
        log(f"[Steam] Preparing 9-language text pack from {steam_resources.name} ...")
        sys.path.insert(0, str(kit_dir / "tools"))
        import pack_steam_langs  # type: ignore
        cnt, langs, total_b = pack_steam_langs.trim_resources(steam_resources, trimmed_out)
        log(f"      Ready: {cnt} files ({', '.join(langs)}) -> {total_b:,} bytes")
        bundled_steam = trimmed_out

    prog(14, "Extrayendo código ARM9 de la ROM...")
    log(f"[2/6] Extracting ROM with {dsd_bin.name} ...")
    if not (extract_dir / "config.yaml").is_file():
        run_cmd([str(dsd_bin), "rom", "extract", "--rom", str(rom_path), "--output-path", str(extract_dir)], env=tool_env, log_fn=log)
    else:
        log("      Reusing existing extraction.")

    prog(22, "Traduciendo funciones ARM/Thumb a C...")
    log("[3/6] Translating ARM9/Thumb functions to C ...")
    # Avoid -I so embedded Python's python312._pth site-packages (capstone) stays active
    run_cmd([
        sys.executable,
        str(kit_dir / "tools" / "recomp" / "recomp.py"),
        str(kit_dir),
        str(gen_dir),
        "--extract", str(extract_dir),
    ], env=tool_env, log_fn=log)

    gen_sources = sorted(gen_dir.glob("*.c"), key=lambda p: p.stat().st_size, reverse=True)
    if not gen_sources:
        raise RuntimeError("Recompiler produced no C source files.")

    gcc = tool_path(vitasdk_bin, "arm-vita-eabi-gcc")
    include_dir = kit_dir / "include"
    cflags = [
        "-std=c11", "-O2", "-DNDEBUG", "-w",
        "-mcpu=cortex-a9", "-mfpu=neon", "-mfloat-abi=hard",
        "-ffunction-sections", "-fdata-sections", "-fno-strict-aliasing", "-fwrapv",
        "-DRT_GAME_LIB", "-DEGG_SINGLE_SCREEN=1", "-DEGG_VITA=1",
        f"-I{include_dir}", f"-I{gen_dir}",
    ]

    prog(26, f"Compilando {len(gen_sources)} archivos C en paralelo ({jobs} hilos)...")
    log(f"[4/6] Compiling {len(gen_sources)} generated C files ({jobs} parallel jobs) ...")
    obj_files: list[pathlib.Path] = []
    tasks: list[tuple[pathlib.Path, pathlib.Path]] = []
    for src in gen_sources:
        obj = obj_dir / f"{src.stem}.o"
        obj_files.append(obj)
        tasks.append((src, obj))

    def compile_one(pair: tuple[pathlib.Path, pathlib.Path]) -> None:
        src, obj = pair
        res = subprocess.run([gcc, *cflags, "-c", str(src), "-o", str(obj)], env=tool_env, capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"Failed to compile {src.name}:\n{res.stderr}")

    done_count = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futs = [pool.submit(compile_one, t) for t in tasks]
        for fut in concurrent.futures.as_completed(futs):
            fut.result()
            done_count += 1
            pct = 26 + int((done_count / len(tasks)) * 60)
            prog(pct, f"Compilando código del juego ({done_count}/{len(tasks)})...")
            if done_count % 5 == 0 or done_count == len(tasks):
                log(f"      Compiled {done_count}/{len(tasks)}")

    prog(88, "Enlazando con el runtime de PS Vita y SDL3...")
    log("[5/6] Linking with precompiled Vita runtime + SDL3 ...")
    elf_path = work_dir / "eggoftime.elf"
    velf_path = work_dir / "eggoftime.velf"
    self_path = work_dir / "eggoftime.self"
    sfo_path = work_dir / "param.sfo"

    link_cmd = [
        gcc, "-Wl,-q", "-O2", "-DNDEBUG",
        "-Wl,-z,nocopyreloc", "-Wl,--gc-sections",
        "-Wl,--section-start=.init_array=0x82030000",
        "-u", "main",
        "-o", str(elf_path),
        "-Wl,--start-group",
        *[str(o) for o in obj_files],
        str(kit_dir / "lib" / "libeggoftime_runtime.a"),
        str(kit_dir / "lib" / "libSDL3.a"),
        "-Wl,--end-group",
        *SCE_STUBS,
    ]
    run_cmd(link_cmd, env=tool_env, log_fn=log)

    prog(94, "Empaquetando eggoftime.vpk (EGGT00001)...")
    log("[6/6] Packaging PlayStation Vita VPK (EGGT00001) ...")
    run_cmd([tool_path(vitasdk_bin, "vita-elf-create"), str(elf_path), str(velf_path)], env=tool_env, log_fn=log)
    run_cmd([tool_path(vitasdk_bin, "vita-make-fself"), "-c", "-s", str(velf_path), str(self_path)], env=tool_env, log_fn=log)
    run_cmd([
        tool_path(vitasdk_bin, "vita-mksfoex"),
        "-d", "ATTRIBUTE2=12",
        "-s", "APP_VER=01.00",
        "-s", "TITLE_ID=EGGT00001",
        "Egg of Time",
        str(sfo_path),
    ], env=tool_env, log_fn=log)

    work_sce_sys = work_dir / "sce_sys"
    if work_sce_sys.exists():
        shutil.rmtree(work_sce_sys)
    shutil.copytree(kit_dir / "sce_sys", work_sce_sys)

    work_vpk = work_dir / "eggoftime.vpk"
    pack_cmd = [
        tool_path(vitasdk_bin, "vita-pack-vpk"),
        "-a", "sce_sys/icon0.png=sce_sys/icon0.png",
        "-a", "sce_sys/pic0.png=sce_sys/pic0.png",
        "-a", "sce_sys/livearea/contents/bg0.png=sce_sys/livearea/contents/bg0.png",
        "-a", "sce_sys/livearea/contents/startup.png=sce_sys/livearea/contents/startup.png",
        "-a", "sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml",
    ]
    (work_dir / "fonts").mkdir(exist_ok=True)
    for name in ("ja.otf", "ko.otf", "zh-Hans.otf", "zh-Hant.otf", "OFL.txt",
                 "ja.bin", "ko.bin", "zh-Hans.bin", "zh-Hant.bin", "Pixel-Licenses.txt"):
        shutil.copy2(kit_dir / "fonts" / name, work_dir / "fonts" / name)
        pack_cmd.extend(["-a", f"fonts/{name}=fonts/{name}"])
    if bundled_steam is not None:
        pack_cmd.extend(["-a", "resources.bin=resources.bin"])
    pack_cmd.extend(["-s", "param.sfo", "-b", "eggoftime.self", "eggoftime.vpk"])
    run_cmd(pack_cmd, cwd=work_dir, env=tool_env, log_fn=log)

    out_vpk.parent.mkdir(parents=True, exist_ok=True)
    if work_vpk.resolve() != out_vpk.resolve():
        shutil.copy2(work_vpk, out_vpk)

    elapsed = time.time() - t0
    prog(100, f"¡Listo! {out_vpk.name} creado ({out_vpk.stat().st_size:,} bytes) en {elapsed:.1f}s")
    log(f"\nSUCCESS: Built {out_vpk} ({out_vpk.stat().st_size:,} bytes) in {elapsed:.1f}s")
    log("Next steps on PS Vita:")
    log(f"  1. Install {out_vpk.name} via VitaShell.")
    log("  2. Copy your CT.nds dump into folder ux0:data/eggoftime/ named CT.nds.")
    if bundled_steam is not None:
        log("  3. Steam translations (9 languages) are bundled inside the VPK.")
        log("     In-game: press SELECT -> System Settings -> Language -> Español (Steam).")
    return out_vpk


def native_file_dialog(kind: str) -> str:
    if os.name == "nt":
        if kind == "out":
            ps = (
                "Add-Type -AssemblyName System.Windows.Forms; "
                "$f = New-Object System.Windows.Forms.Form -Property @{TopMost=$true}; "
                "$d = New-Object System.Windows.Forms.SaveFileDialog; "
                "$d.Title = 'Guardar eggoftime.vpk como...'; "
                "$d.Filter = 'PlayStation Vita VPK (*.vpk)|*.vpk|All files (*.*)|*.*'; "
                "$d.FileName = 'eggoftime.vpk'; "
                "if ($d.ShowDialog($f) -eq [System.Windows.Forms.DialogResult]::OK) { Write-Output $d.FileName }; "
                "$f.Dispose()"
            )
        else:
            if kind == "rom":
                flt = "Nintendo DS ROM (*.nds)|*.nds|All files (*.*)|*.*"
                title = "Selecciona tu ROM de Chrono Trigger (.nds)"
            else:
                flt = "Steam resources.bin (*.bin)|*.bin|All files (*.*)|*.*"
                title = "Selecciona resources.bin de Steam (completo o recortado)"
            ps = (
                "Add-Type -AssemblyName System.Windows.Forms; "
                "$f = New-Object System.Windows.Forms.Form -Property @{TopMost=$true}; "
                "$d = New-Object System.Windows.Forms.OpenFileDialog; "
                f"$d.Title = '{title}'; $d.Filter = '{flt}'; "
                "if ($d.ShowDialog($f) -eq [System.Windows.Forms.DialogResult]::OK) { Write-Output $d.FileName }; "
                "$f.Dispose()"
            )
        res = subprocess.run(
            ["powershell", "-NoProfile", "-STA", "-Command", ps],
            capture_output=True, text=True,
        )
        return res.stdout.strip()
    return ""


def launch_web_ui() -> int:
    kit_dir = pathlib.Path(__file__).resolve().parent
    state = {
        "state": "idle",
        "progress": 0,
        "message": "Listo para compilar.",
        "logs": ["Esperando selección de ROM..."],
        "output_path": str(kit_dir / "eggoftime.vpk"),
    }
    lock = threading.Lock()

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args) -> None:
            pass

        def _send_json(self, obj: dict, code: int = 200) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            if parsed.path == "/":
                raw = LOCAL_UI_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
                return
            if parsed.path == "/api/status":
                with lock:
                    self._send_json(dict(state))
                return
            if parsed.path == "/api/pick":
                qs = urllib.parse.parse_qs(parsed.query)
                kind = (qs.get("kind") or ["rom"])[0]
                chosen = native_file_dialog(kind)
                rom_info = ""
                if chosen and kind == "rom":
                    try:
                        d = sha1_file(pathlib.Path(chosen))
                        if d in KNOWN_ROMS:
                            reg, code = KNOWN_ROMS[d]
                            rom_info = f"ROM verificada: {reg} ({code}) · SHA-1 OK"
                        else:
                            rom_info = f"Aviso: SHA-1 {d[:12]}... no coincide con una ROM limpia soportada."
                    except Exception as exc:
                        rom_info = f"Error leyendo ROM: {exc}"
                self._send_json({"path": chosen, "rom_info": rom_info})
                return
            self.send_error(404)

        def do_POST(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            if parsed.path == "/api/open-output":
                with lock:
                    out_p = pathlib.Path(state["output_path"])
                if os.name == "nt" and out_p.exists():
                    subprocess.Popen(["explorer", "/select,", str(out_p)])
                self._send_json({"ok": True})
                return
            if parsed.path == "/api/build":
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length).decode("utf-8"))
                rom = str(body.get("rom", "")).strip()
                steam = str(body.get("steam", "")).strip()
                out = str(body.get("out", "eggoftime.vpk")).strip() or "eggoftime.vpk"
                with lock:
                    if state["state"] == "running":
                        self._send_json({"ok": False, "error": "Ya hay una compilación en curso."})
                        return
                    state["state"] = "running"
                    state["progress"] = 2
                    state["message"] = "Iniciando compilación..."
                    state["logs"] = []

                def worker() -> None:
                    def add_log(m: str) -> None:
                        with lock:
                            state["logs"].append(m)
                            if len(state["logs"]) > 400:
                                state["logs"] = state["logs"][-400:]

                    def set_prog(pct: int, msg: str) -> None:
                        with lock:
                            state["progress"] = pct
                            state["message"] = msg

                    try:
                        out_p = build_vpk(
                            rom_path=pathlib.Path(rom),
                            out_vpk=pathlib.Path(out),
                            work_dir=kit_dir / "work",
                            jobs=max(1, os.cpu_count() or 4),
                            steam_resources=pathlib.Path(steam) if steam else None,
                            log_fn=add_log,
                            progress_fn=set_prog,
                        )
                        with lock:
                            state["state"] = "done"
                            state["progress"] = 100
                            state["output_path"] = str(out_p)
                    except Exception as exc:
                        add_log(f"ERROR: {exc}")
                        with lock:
                            state["state"] = "error"
                            state["message"] = f"Error: {exc}"

                threading.Thread(target=worker, daemon=True).start()
                self._send_json({"ok": True})
                return
            self.send_error(404)

    class ReusableTCP(socketserver.ThreadingTCPServer):
        allow_reuse_address = True

    with ReusableTCP(("127.0.0.1", 0), Handler) as httpd:
        port = httpd.server_address[1]
        url = f"http://127.0.0.1:{port}/"
        print(f"Egg of Time Vita Builder UI running at {url}", flush=True)
        print("Close this window when you are done building eggoftime.vpk.", flush=True)
        webbrowser.open(url)
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            return 0
    return 0


def main() -> int:
    if len(sys.argv) == 1 or "--web" in sys.argv[1:] or "--gui" in sys.argv[1:]:
        return launch_web_ui()

    ap = argparse.ArgumentParser(description="Build eggoftime.vpk from your Chrono Trigger DS ROM.")
    ap.add_argument("rom", help="Path to your unmodified Chrono Trigger (.nds) ROM dump")
    ap.add_argument("-o", "--output", default="eggoftime.vpk", help="Output VPK path (default: eggoftime.vpk)")
    ap.add_argument("-s", "--steam-resources", default=None, help="Optional Steam resources.bin (full or trimmed) to embed for 9 languages")
    ap.add_argument("-j", "--jobs", type=int, default=max(1, os.cpu_count() or 4), help="Parallel compile jobs")
    ap.add_argument("--work-dir", default="work", help="Working directory for extract/gen/obj (default: ./work)")
    args = ap.parse_args()

    try:
        build_vpk(
            rom_path=pathlib.Path(args.rom),
            out_vpk=pathlib.Path(args.output),
            work_dir=pathlib.Path(args.work_dir),
            jobs=args.jobs,
            steam_resources=pathlib.Path(args.steam_resources) if args.steam_resources else None,
        )
        return 0
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
'''

BUILD_VPK_BAT = r'''@echo off
setlocal
set "KIT=%~dp0"
set "PY=%KIT%python\python.exe"
if not exist "%PY%" set "PY=python"
if "%~1"=="" (
    "%PY%" "%KIT%build_vpk.py" --web
) else (
    "%PY%" "%KIT%build_vpk.py" %*
    if errorlevel 1 pause
)
'''

BUILD_VPK_SH = '''#!/usr/bin/env bash
set -euo pipefail
if [[ $# -lt 1 ]]; then
  exec python3 "$(dirname "$0")/build_vpk.py" --web
fi
exec python3 "$(dirname "$0")/build_vpk.py" "$@"
'''

README_PORTABLE_WIN64 = '''Egg of Time — PlayStation Vita Portable Builder (Windows x64)
=============================================================

[ESPAÑOL] — SIN INSTALACIONES
-----------------------------
Todo lo necesario ya viene dentro de esta carpeta (VitaSDK, Python 3.12,
Capstone, dsd.exe, motor de PS Vita, SDL3 y LiveArea). No necesitas instalar nada.

1. Haz doble clic en Build_VPK.bat (se abrirá una ventana en tu navegador).
2. Elige tu ROM limpia de Chrono Trigger (.nds):
   - Europa (YQUP): SHA-1 a6c69d789a6f2e31b27fba950423bea3c2f30a37
   - USA    (YQUE): SHA-1 11f9e8204e484eab42181b210c9f214584be75bf
   - Japón  (YQUJ): SHA-1 afc91a3f1f6c1bd02845b76416239e4dabfae19f
   (Opcional para Español y 8 idiomas más: elige también el archivo resources.bin
   de tu copia de Steam, completo o recortado, para integrarlo en la VPK.)
   Las fuentes de japonés, coreano y chino se incluyen automáticamente.
   Su legibilidad sigue en pruebas. Algunos caracteres aún pueden ser difíciles de leer.
3. Pulsa "Crear eggoftime.vpk" y espera a que termine.
4. Instala eggoftime.vpk con VitaShell y copia tu ROM dentro de la carpeta
   ux0:data/eggoftime/ con el nombre CT.nds.

[ENGLISH] — NO INSTALLATION REQUIRED
------------------------------------
Everything needed to build eggoftime.vpk (VitaSDK C toolchain, Python 3.12,
Capstone, ds-decomp v0.12.1, precompiled Vita runtime, SDL3 3.4.18, and
LiveArea assets) is already bundled inside this folder.

No copyrighted game code, ROMs, or Steam data are included.

1. Double-click Build_VPK.bat (opens the local builder in your web browser).
2. Pick your unmodified Chrono Trigger (Nintendo DS) .nds ROM dump:
   - Europe (YQUP): SHA-1 a6c69d789a6f2e31b27fba950423bea3c2f30a37
   - USA    (YQUE): SHA-1 11f9e8204e484eab42181b210c9f214584be75bf
   - Japan  (YQUJ): SHA-1 afc91a3f1f6c1bd02845b76416239e4dabfae19f
   (Optional for Spanish + 8 more languages: pick your Steam copy's
   resources.bin — either full or web-trimmed — to embed all 9 languages.)
   Japanese, Korean and Chinese fonts are included automatically.
   Rendering is experimental. Some characters may still be hard to read.
3. Click "Crear eggoftime.vpk" and wait for it to finish.
4. Install eggoftime.vpk via VitaShell, then create folder ux0:data/eggoftime/
   and copy your ROM inside it named CT.nds.
   For Spanish, press SELECT -> System Settings -> Language -> Español (Steam).
'''

THIRD_PARTY_NOTICES = '''Bundled Open-Source Tools (Windows Portable Builder)
====================================================
- Egg of Time runtime & recompiler: MIT License (see LICENSE.md)
- SDL3 3.4.18 (libSDL3.a & SceGxm .gxp shaders): zlib License (https://libsdl.org)
- VitaSDK & GNU Arm Embedded Toolchain (vitasdk/): GPLv3 / LGPL / MIT / BSD (https://vitasdk.org)
- Python 3.12 Embeddable (python/): PSF License v2 (https://www.python.org)
- Capstone (python/Lib/site-packages/capstone): BSD 3-Clause License (https://www.capstone-engine.org)
- ds-decomp / dsd v0.12.1 (tools/dsd/dsd.exe): MIT / Apache-2.0 (https://github.com/AetiasHax/ds-decomp)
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


def download_file(url: str, dst: pathlib.Path) -> pathlib.Path:
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.is_file() and dst.stat().st_size > 0:
        return dst
    print(f"Downloading {url} ...", flush=True)
    req = urllib.request.Request(url, headers={"User-Agent": "EggOfTime-Vita-Packager/1.0"})
    with urllib.request.urlopen(req) as resp, dst.open("wb") as out:
        shutil.copyfileobj(resp, out)
    return dst


def resolve_latest_vitasdk_win_url() -> str:
    try:
        req = urllib.request.Request(
            "https://api.github.com/repos/vitasdk/autobuilds/releases?per_page=25",
            headers={"Accept": "application/vnd.github+json", "User-Agent": "EggOfTime-Vita-Packager/1.0"},
        )
        with urllib.request.urlopen(req, timeout=20) as resp:
            releases = json.loads(resp.read().decode("utf-8"))
        for rel in releases:
            tag = rel.get("tag_name", "")
            if "softfp" in tag.lower():
                continue
            for asset in rel.get("assets", []):
                name = asset.get("name", "")
                if re.match(r"^vitasdk-x86_64-w64-mingw32.*\.tar\.bz2$", name):
                    return asset["browser_download_url"]
    except Exception as exc:
        print(f"Warning: GitHub API lookup failed ({exc}); using pinned VitaSDK Windows snapshot.", flush=True)
    return VITASDK_WIN_FALLBACK_URL


def copy_trimmed_vitasdk_win(src_sdk: pathlib.Path, dst_sdk: pathlib.Path) -> None:
    """Copies only C compiler, linker, Vita tools, C headers/libs, and SCE stubs."""
    # 1. bin/ (required executables + all runtime DLLs)
    src_bin = src_sdk / "bin"
    dst_bin = dst_sdk / "bin"
    dst_bin.mkdir(parents=True, exist_ok=True)
    for item in src_bin.iterdir():
        if not item.is_file():
            continue
        low = item.name.lower()
        if low.endswith(".dll") or low in VITASDK_KEEP_BINS:
            shutil.copy2(item, dst_bin / item.name)

    # 2. libexec/gcc/arm-vita-eabi/<ver>/ (cc1.exe, collect2.exe, lto-wrapper.exe, dlls)
    libexec_root = src_sdk / "libexec" / "gcc" / "arm-vita-eabi"
    if libexec_root.is_dir():
        for ver_dir in libexec_root.iterdir():
            if not ver_dir.is_dir():
                continue
            out_dir = dst_sdk / "libexec" / "gcc" / "arm-vita-eabi" / ver_dir.name
            out_dir.mkdir(parents=True, exist_ok=True)
            for item in ver_dir.iterdir():
                if not item.is_file():
                    continue
                low = item.name.lower()
                if low in {"cc1.exe", "collect2.exe", "lto-wrapper.exe"} or low.endswith(".dll"):
                    shutil.copy2(item, out_dir / item.name)

    # 3. lib/gcc/arm-vita-eabi/<ver>/ (crt*, libgcc*, include*, skip plugin/fpu/softfp if huge? Keep all small crt/libgcc)
    libgcc_root = src_sdk / "lib" / "gcc" / "arm-vita-eabi"
    if libgcc_root.is_dir():
        shutil.copytree(
            libgcc_root,
            dst_sdk / "lib" / "gcc" / "arm-vita-eabi",
            ignore=shutil.ignore_patterns("plugin", "install-tools"),
        )

    # 4. arm-vita-eabi/bin/ (as.exe, ld.exe, ar.exe, ranlib.exe, strip.exe, objcopy.exe)
    target_bin = src_sdk / "arm-vita-eabi" / "bin"
    if target_bin.is_dir():
        dst_tbin = dst_sdk / "arm-vita-eabi" / "bin"
        dst_tbin.mkdir(parents=True, exist_ok=True)
        for item in target_bin.iterdir():
            if item.is_file() and item.name.lower() in {"as.exe", "ld.exe", "ld.bfd.exe", "ar.exe", "ranlib.exe", "strip.exe", "objcopy.exe"}:
                shutil.copy2(item, dst_tbin / item.name)

    # 5. arm-vita-eabi/include/ (C + PSP2 headers, excluding C++ headers)
    target_inc = src_sdk / "arm-vita-eabi" / "include"
    if target_inc.is_dir():
        shutil.copytree(
            target_inc,
            dst_sdk / "arm-vita-eabi" / "include",
            ignore=shutil.ignore_patterns("c++"),
        )

    # 6. arm-vita-eabi/lib/ (libc, libm, crt0, SCE stubs, linker scripts; exclude libstdc++ / libsupc++ / libgfortran)
    target_lib = src_sdk / "arm-vita-eabi" / "lib"
    if target_lib.is_dir():
        shutil.copytree(
            target_lib,
            dst_sdk / "arm-vita-eabi" / "lib",
            ignore=shutil.ignore_patterns("libstdc++*", "libsupc++*", "libgfortran*", "libquadmath*", "libgomp*"),
        )


def inspect_vitasdk_abi(sdk_dir: pathlib.Path) -> dict[str, str]:
    """Reads newlib version and ARM jmp_buf layout from VitaSDK headers."""
    newlib_hdr = sdk_dir / "arm-vita-eabi" / "include" / "_newlib_version.h"
    setjmp_hdr = sdk_dir / "arm-vita-eabi" / "include" / "machine" / "setjmp.h"
    if not newlib_hdr.is_file() or not setjmp_hdr.is_file():
        raise SystemExit(f"ERROR: Missing newlib/setjmp headers inside VitaSDK: {sdk_dir}")

    newlib_text = newlib_hdr.read_text(encoding="utf-8", errors="replace")
    m_ver = re.search(r'#define\s+_NEWLIB_VERSION\s+"([^"]+)"', newlib_text)
    if not m_ver:
        raise SystemExit(f"ERROR: Could not parse _NEWLIB_VERSION from {newlib_hdr}")

    setjmp_text = setjmp_hdr.read_text(encoding="utf-8", errors="replace")
    m_arm = re.search(
        r"#if\s+defined\(__arm__\)\s*\|\|\s*defined\(__thumb__\)(.*?)#endif",
        setjmp_text,
        re.S,
    )
    if not m_arm:
        raise SystemExit(f"ERROR: Could not locate ARM block in {setjmp_hdr}")
    arm_block = m_arm.group(1)
    m_len = re.search(r"#define\s+_JBLEN\s+(\S+)", arm_block)
    if not m_len:
        raise SystemExit(f"ERROR: Could not parse _JBLEN in {setjmp_hdr}")
    m_type = re.search(r"#define\s+_JBTYPE\s+(.+)", arm_block)
    jbtype = " ".join(m_type.group(1).split()) if m_type else "int"
    return {
        "newlib_version": m_ver.group(1),
        "jblen": m_len.group(1),
        "jbtype": jbtype,
    }


def verify_vitasdk_abi(sdk_dir: pathlib.Path, expected_abi_path: pathlib.Path) -> None:
    expected = json.loads(expected_abi_path.read_text(encoding="utf-8"))
    actual = inspect_vitasdk_abi(sdk_dir)
    for key in ("newlib_version", "jblen", "jbtype"):
        if str(actual.get(key)) != str(expected.get(key)):
            raise SystemExit(
                f"ABORT: VitaSDK ABI mismatch for {key}: "
                f"runtime built with {expected.get(key)!r}, bundled Windows SDK has {actual.get(key)!r}"
            )
    print(
        f"      Verified VitaSDK ABI parity: newlib={actual['newlib_version']}, "
        f"_JBLEN={actual['jblen']}, _JBTYPE={actual['jbtype']}",
        flush=True,
    )


def bundle_portable_win64_tools(
    stage: pathlib.Path,
    cache_dir: pathlib.Path,
    local_vitasdk: pathlib.Path | None,
    vitasdk_win_url: str = "",
    expected_abi: pathlib.Path | None = None,
) -> None:
    cache_dir.mkdir(parents=True, exist_ok=True)

    # 1. ds-decomp (dsd.exe v0.12.1)
    dsd_cache = download_file(DSD_WIN_URL, cache_dir / "dsd-windows-x86_64.exe")
    dst_dsd = stage / "tools" / "dsd" / "dsd.exe"
    dst_dsd.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(dsd_cache, dst_dsd)

    # 2. Embedded Python 3.12.8 (win_amd64) + Capstone wheel
    py_zip = download_file(PY_EMBED_URL, cache_dir / "python-3.12.8-embed-amd64.zip")
    py_dir = stage / "python"
    py_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(py_zip) as zf:
        zf.extractall(py_dir)

    # Enable site-packages in python312._pth
    pth = py_dir / "python312._pth"
    if pth.is_file():
        lines = [ln for ln in pth.read_text(encoding="utf-8").splitlines() if ln.strip() != "#import site"]
        lines.extend(["Lib/site-packages", "import site"])
        pth.write_text("\n".join(lines) + "\n", encoding="utf-8")

    # Fetch Windows x64 Capstone wheel and unpack into python/Lib/site-packages
    whl_dir = cache_dir / "wheels"
    whl_dir.mkdir(parents=True, exist_ok=True)
    wheels = list(whl_dir.glob("capstone-*win_amd64*.whl"))
    if not wheels:
        subprocess.run(
            [
                sys.executable, "-m", "pip", "download",
                "--no-deps", "--only-binary=:all:",
                "--platform", "win_amd64",
                "--python-version", "312",
                "--dest", str(whl_dir),
                "capstone",
            ],
            check=True,
        )
        wheels = list(whl_dir.glob("capstone-*win_amd64*.whl"))
    if not wheels:
        raise SystemExit("ERROR: Failed to download Windows win_amd64 wheel for capstone.")

    site_pkg = py_dir / "Lib" / "site-packages"
    site_pkg.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(wheels[0]) as zf:
        zf.extractall(site_pkg)

    # 3. Trimmed hard-float VitaSDK Windows x64
    if local_vitasdk and (local_vitasdk / "bin" / "arm-vita-eabi-gcc.exe").is_file():
        print(f"Using local Windows VitaSDK from {local_vitasdk} ...", flush=True)
        copy_trimmed_vitasdk_win(local_vitasdk, stage / "vitasdk")
    else:
        sdk_url = vitasdk_win_url.strip() or VITASDK_WIN_URL
        sdk_tar = download_file(sdk_url, cache_dir / pathlib.Path(sdk_url).name)
        sdk_extract = cache_dir / "vitasdk_win_extracted"
        if not (sdk_extract / "vitasdk" / "bin" / "arm-vita-eabi-gcc.exe").is_file():
            if sdk_extract.exists():
                shutil.rmtree(sdk_extract)
            sdk_extract.mkdir(parents=True, exist_ok=True)
            print(f"Extracting {sdk_tar.name} ...", flush=True)
            with tarfile.open(sdk_tar, "r:bz2") as tf:
                tf.extractall(sdk_extract)
        src_sdk = sdk_extract / "vitasdk"
        if not src_sdk.is_dir():
            # Fallback if archive extracts directly without top-level vitasdk/
            src_sdk = sdk_extract
        copy_trimmed_vitasdk_win(src_sdk, stage / "vitasdk")

    if expected_abi is not None:
        verify_vitasdk_abi(stage / "vitasdk", expected_abi)

    (stage / "licenses" / "THIRD-PARTY-NOTICES.txt").parent.mkdir(parents=True, exist_ok=True)
    (stage / "licenses" / "THIRD-PARTY-NOTICES.txt").write_text(THIRD_PARTY_NOTICES, encoding="utf-8", newline="\n")


def main() -> int:
    ap = argparse.ArgumentParser(description="Package EggOfTime Vita Builder archive")
    ap.add_argument("--version", default="v0.5.1", help="Release version label (e.g. v0.5.1)")
    ap.add_argument("--build-dir", default="build-vita", help="Completed Vita CMake build directory")
    ap.add_argument("--out-dir", default="dist-builder", help="Output directory for zip and checksums")
    ap.add_argument("--portable-win64", action="store_true", help="Bundle Windows VitaSDK + Python 3.12 + Capstone + dsd.exe (zero-install)")
    ap.add_argument("--skip-strip", action="store_true", help="Assume prebuilt libeggoftime_runtime.a and libSDL3.a are already stripped/audited")
    ap.add_argument("--cache-dir", default="", help="Optional download cache directory for portable tools")
    ap.add_argument("--local-win-vitasdk", default="", help="Optional existing Windows VitaSDK directory (avoids redownload on Windows)")
    ap.add_argument("--vitasdk-win-url", default="", help="Pinned VitaSDK Windows tarball URL matching runtime build")
    ap.add_argument("--expected-abi", default="", help="Path to vitasdk_abi.json to enforce newlib/setjmp ABI parity")
    args = ap.parse_args()

    repo = pathlib.Path(__file__).resolve().parent.parent
    build_dir = (repo / args.build_dir).resolve()
    out_dir = pathlib.Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    prebuilt_rt = build_dir / "libeggoftime_runtime.a"
    runtime_objs = []
    if not prebuilt_rt.is_file():
        runtime_sources = parse_runtime_sources(repo / "CMakeLists.txt")
        obj_root = build_dir / "CMakeFiles" / "eggoftime.dir"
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

    ar_bin = "" if args.skip_strip else find_vitasdk_tool("arm-vita-eabi-ar")
    strip_bin = "" if args.skip_strip else find_vitasdk_tool("arm-vita-eabi-strip")
    nm_bin = "" if args.skip_strip else find_vitasdk_tool("arm-vita-eabi-nm")

    suffix = "-win64" if args.portable_win64 else ""
    kit_name = f"EggOfTime-Vita-Builder-{args.version}{suffix}"

    with tempfile.TemporaryDirectory() as tmp:
        stage = pathlib.Path(tmp) / kit_name
        (stage / "lib").mkdir(parents=True)
        (stage / "include").mkdir(parents=True)

        rt_archive = stage / "lib" / "libeggoftime_runtime.a"
        if prebuilt_rt.is_file():
            shutil.copy2(prebuilt_rt, rt_archive)
        else:
            subprocess.run([ar_bin, "rcs", str(rt_archive), *[str(o) for o in runtime_objs]], check=True)
        if not args.skip_strip:
            subprocess.run([strip_bin, "--strip-debug", str(rt_archive)], check=True)
            nm_out = subprocess.check_output([nm_bin, "--defined-only", str(rt_archive)], text=True)
            if re.search(r"\bfunc_(main|itcm|ov\d{3})_[0-9a-f]{8}\b", nm_out):
                raise SystemExit("ABORT: Recompiled game symbols detected in libeggoftime_runtime.a!")

        dst_sdl = stage / "lib" / "libSDL3.a"
        shutil.copy2(sdl3_lib, dst_sdl)
        if not args.skip_strip:
            subprocess.run([strip_bin, "--strip-debug", str(dst_sdl)], check=True)

        for hdr in (repo / "runtime").rglob("*.h"):
            rel = hdr.relative_to(repo / "runtime")
            dst = stage / "include" / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(hdr, dst)

        shutil.copytree(repo / "config", stage / "config")
        (stage / "tools").mkdir(parents=True, exist_ok=True)
        shutil.copytree(
            repo / "tools" / "recomp",
            stage / "tools" / "recomp",
            ignore=shutil.ignore_patterns("__pycache__", "*.pyc"),
        )
        shutil.copy2(repo / "tools" / "pack_steam_langs.py", stage / "tools" / "pack_steam_langs.py")
        shutil.copytree(repo / "res" / "vita" / "sce_sys", stage / "sce_sys")
        shutil.copytree(repo / "res" / "vita" / "fonts", stage / "fonts")
        shutil.copy2(repo / "LICENSE.md", stage / "LICENSE.md")
        if (repo / "res" / "licenses").is_dir():
            shutil.copytree(repo / "res" / "licenses", stage / "licenses")

        if args.portable_win64:
            cache_dir = pathlib.Path(args.cache_dir).resolve() if args.cache_dir else (pathlib.Path(tmp) / "cache")
            local_sdk = pathlib.Path(args.local_win_vitasdk).resolve() if args.local_win_vitasdk else None
            expected_abi = pathlib.Path(args.expected_abi).resolve() if args.expected_abi else None
            bundle_portable_win64_tools(stage, cache_dir, local_sdk, args.vitasdk_win_url, expected_abi)

        (stage / "build_vpk.py").write_text(BUILD_VPK_PY, encoding="utf-8", newline="\n")
        (stage / "Build_VPK.bat").write_text(BUILD_VPK_BAT, encoding="utf-8", newline="\r\n")
        (stage / "build_vpk.sh").write_text(BUILD_VPK_SH, encoding="utf-8", newline="\n")
        (stage / "README-Builder.txt").write_text(README_PORTABLE_WIN64, encoding="utf-8", newline="\n")

        zip_name = f"{kit_name}.zip"
        zip_path = out_dir / zip_name
        print(f"Compressing {zip_name} ...", flush=True)
        with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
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
