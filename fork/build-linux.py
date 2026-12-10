#!/usr/bin/env python3
"""Builds this fork of PDFium from this checkout for Linux x64, and
packages it as dist/pdfium-linux-x64.tgz (lib/libpdfium.so, include/, licenses/, BUILD_INFO; the layout of
pdfium-binaries' Linux archive) and dist/pdfium-linux-x64-static.tgz (the same with lib/libpdfium.a,
the static library with Chromium's libc++ inside), each with its SHA-256. It cross-compiles the same for Linux arm64,
as dist/pdfium-linux-arm64.tgz and dist/pdfium-linux-arm64-static.tgz. It also builds the static library for
wasm32-wasip1 with wasi-sdk, as dist/pdfium-wasm32.tgz (fork/wasm, and README's "WebAssembly"). The Apple builds are fork/build.sh's;
this is the same source, the same gn args (less the Apple ones) and the same licences, on a Linux machine. See
fork/README.md.

  fork/build-linux.py sync                   depot_tools, wasi-sdk, .gclient (target_os linux, target_cpu arm64)
                                             and PDFium's DEPS
  fork/build-linux.py build                  compile and package into dist/
  fork/build-linux.py all                    sync, then build
  fork/build-linux.py unittests [<filter>]   build and run PDFium's pdfium_unittests

Layout as build.sh's: this checkout is a directory named "pdfium" whose parent is the gclient root (.gclient,
depot_tools/, dist/). Its gclient root is its own, on the Linux machine: a root's .gclient names one target OS.
"""
import os
import re
import shutil
import subprocess
import sys
import tarfile
import time
from datetime import datetime, timezone
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent
ROOT = SRC.parent
OUT = SRC / "out" / "linux-x64"
OUT_ARM64 = SRC / "out" / "linux-arm64"
OUT_WASM = SRC / "out" / "wasm32"
DIST = ROOT / "dist"
DEPOT_TOOLS = Path(os.environ.get("DEPOT_TOOLS", ROOT / "depot_tools"))
REPO_URL = "https://github.com/encodeous/pdfium.git"
# The assets and the library each one holds.
ASSETS = {"pdfium-linux-x64.tgz": OUT / "libpdfium.so", "pdfium-linux-x64-static.tgz": OUT / "obj" / "libpdfium.a",
          "pdfium-linux-arm64.tgz": OUT_ARM64 / "libpdfium.so",
          "pdfium-linux-arm64-static.tgz": OUT_ARM64 / "obj" / "libpdfium.a",
          "pdfium-wasm32.tgz": OUT_WASM / "obj" / "libpdfium.a"}
# The wasi-sdk of the wasm32 build, which fork/wasm/clang.py finds in the gclient root.
WASI_SDK = ROOT / "wasi-sdk"
WASI_SDK_URL = "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-34/wasi-sdk-34.0-x86_64-linux.tar.gz"
WASI_SDK_SHA256 = "b761e3a0721dbae9c09a0059e5fdb2bf917d1b4a8a7b430fb3b5aafb0984b2c4"


def upstream():
    """fork/UPSTREAM's BRANCH, COMMIT and MILESTONE."""
    text = (SRC / "fork" / "UPSTREAM").read_text()
    return dict(re.findall(r"^([A-Z]+)=(\S+)", text, re.M))


UP = upstream()
NUM = UP["BRANCH"].split("/")[1]
ARGS = ["is_debug=false", "is_component_build=false", "pdf_is_standalone=true", "pdf_enable_v8=false",
        "pdf_enable_xfa=false", "pdf_enable_brotli=false", "pdf_use_partition_alloc=false",
        "clang_use_chrome_plugins=false", "treat_warnings_as_errors=false", "symbol_level=0",
        'target_os="linux"', 'target_cpu="x64"']
# linux-arm64: the same for arm64, with Chromium's Debian arm64 sysroot, which gclient gets for the target_cpu arm64
# of .gclient.
ARGS_ARM64 = [arg for arg in ARGS if not arg.startswith("target_cpu=")] + ['target_cpu="arm64"']
# wasm32: the same, with the toolchain of fork/wasm and the libc++ of wasi-sdk.
ARGS_WASM = ARGS + ["use_custom_libcxx=false", 'custom_toolchain="//fork/wasm:wasm32"',
                    'host_toolchain="//build/toolchain/linux:clang_x64"']

os.environ.update(PATH=f"{DEPOT_TOOLS}:{os.environ['PATH']}", DEPOT_TOOLS_METRICS="0",
                  GCLIENT_SUPPRESS_GIT_VERSION_WARNING="1", GIT_TERMINAL_PROMPT="0")


def log(msg):
    print(f"build-linux: {msg}", flush=True)


def run(cmd, **kw):
    subprocess.run(cmd, check=True, **kw)


def git(*args):
    return subprocess.run(["git", "-C", str(SRC), *args], check=True, capture_output=True, text=True).stdout.strip()


def sync_wasi_sdk():
    if (WASI_SDK / "bin" / "clang").is_file():
        return
    tgz = ROOT / "wasi-sdk.tar.gz"
    run(["curl", "-fsSL", "-o", str(tgz), WASI_SDK_URL])
    sha = subprocess.run(["sha256sum", str(tgz)], check=True, capture_output=True, text=True).stdout.split()[0]
    if sha != WASI_SDK_SHA256:
        sys.exit(f"build-linux: {WASI_SDK_URL} has the SHA-256 {sha}")
    WASI_SDK.mkdir()
    run(["tar", "-xzf", str(tgz), "-C", str(WASI_SDK), "--strip-components=1"])
    tgz.unlink()


def sync():
    sync_wasi_sdk()
    if not DEPOT_TOOLS.is_dir():
        run(["git", "clone", "--depth", "1", "https://chromium.googlesource.com/chromium/tools/depot_tools.git",
             str(DEPOT_TOOLS)])
    (ROOT / ".gclient").write_text(f"""solutions = [{{
  "name": "pdfium",
  "url": "{REPO_URL}@refs/heads/fork/chromium-{NUM}",
  "managed": False,
  "custom_deps": {{}},
  "custom_vars": {{"checkout_configuration": "minimal"}},
}}]
target_os = ["linux"]
target_cpu = ["arm64"]
""")
    head = git("rev-parse", "HEAD")
    run(["gclient", "sync", "--no-history", "--shallow", "--force", "--reset", "-D"], cwd=ROOT)
    if git("rev-parse", "HEAD") != head:
        sys.exit(f"build-linux: gclient moved the checkout from {head}")
    log(f"DEPS synced for {git('rev-parse', '--short', 'HEAD')}")


def compile_(*targets, out=OUT, args=ARGS):
    log(f"gn gen {out.name}")
    run(["gn", "gen", str(out), f"--args={' '.join(args)}"], cwd=SRC)
    t0 = time.time()
    run([str(SRC / "third_party" / "ninja" / "ninja"), "-C", str(out), *targets])
    log(f"{' '.join(targets)} in {time.time() - t0:.0f} s")


def licenses():
    """build.sh's LICENSES list: (file in licenses/, source, name, licence)."""
    text = (SRC / "fork" / "build.sh").read_text()
    return re.findall(r'^  "([^|]*)\|([^|]*)\|([^|]*)\|([^"]*)"$', text, re.M)


def build_info(commit, dirty):
    changes = git("log", "--reverse", "--format=  %h %s", f"{UP['COMMIT']}..{commit}", "--", ".", ":!fork", ":!.github")
    cc = subprocess.run([str(SRC / "third_party/llvm-build/Release+Asserts/bin/clang"), "--version"],
                        capture_output=True, text=True).stdout.splitlines()[0]
    return (f"PDFium ({REPO_URL}), Linux x64 and arm64, and wasm32\n"
            f"commit: {commit} ({git('rev-parse', '--abbrev-ref', 'HEAD')}){', with uncommitted changes' if dirty else ''}\n"
            f"upstream: {UP['BRANCH']} at {UP['COMMIT']} (Chrome {UP['MILESTONE']})\n"
            f"version: {UP['MILESTONE']}.0.{NUM}\n"
            f"changes on top of upstream:\n{changes}\n"
            f"built: {datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')}, {cc}, PDFium's Debian sysroot\n"
            f"gn args:\n  linux-x64: {' '.join(ARGS)}\n  linux-arm64: {' '.join(ARGS_ARM64)}\n  wasm32: {' '.join(ARGS_WASM)}\n")


def package(commit, dirty):
    stage = DIST / ".linux"
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True)
    shutil.copytree(SRC / "public", stage / "include", ignore=shutil.ignore_patterns("DEPS", "PRESUBMIT.py", "README", "*.md"))
    (stage / "licenses").mkdir()
    for file, source, _, _ in licenses():
        shutil.copy2(SRC / source, stage / "licenses" / file)
    (stage / "BUILD_INFO").write_text(build_info(commit, dirty))
    shutil.copy2(stage / "BUILD_INFO", DIST / "BUILD_INFO.linux")

    def clean(info):  # the same bytes for the same build
        info.uid = info.gid = 0
        info.uname = info.gname = ""
        info.mtime = 0
        return info
    for asset, lib in ASSETS.items():
        shutil.rmtree(stage / "lib", ignore_errors=True)
        (stage / "lib").mkdir()
        shutil.copy2(lib, stage / "lib" / lib.name)
        tgz = DIST / asset
        with tarfile.open(tgz, "w:gz") as tar:
            for name in ("lib", "include", "licenses", "BUILD_INFO"):
                tar.add(stage / name, arcname=name, filter=clean)
        sha = subprocess.run(["sha256sum", tgz.name], cwd=DIST, check=True, capture_output=True, text=True).stdout
        (DIST / f"{asset}.sha256").write_text(sha)
        log(f"{tgz} ({tgz.stat().st_size} bytes)")
        log(f"sha256 {sha.split()[0]}")
    shutil.rmtree(stage)


def build():
    if not ((ROOT / ".gclient").is_file() and (SRC / "third_party" / "ninja").is_dir()):
        sys.exit("build-linux: no DEPS checkout; run fork/build-linux.py sync")
    commit = git("rev-parse", "HEAD")
    dirty = git("status", "--porcelain", "--untracked-files=no")
    if subprocess.run(["git", "-C", str(SRC), "merge-base", "--is-ancestor", UP["COMMIT"], commit]).returncode:
        sys.exit(f"build-linux: HEAD isn't based on {UP['BRANCH']} at {UP['COMMIT']} (fork/UPSTREAM)")
    if dirty:
        log("warning: uncommitted changes; the build can't be released")
    compile_("pdfium", "pdfium_static")
    compile_("pdfium", "pdfium_static", out=OUT_ARM64, args=ARGS_ARM64)
    sync_wasi_sdk()
    compile_("pdfium_static", out=OUT_WASM, args=ARGS_WASM)
    DIST.mkdir(exist_ok=True)
    package(commit, dirty)


def main(argv):
    cmd = argv[0] if argv else ""
    if cmd == "sync":
        sync()
    elif cmd == "build":
        build()
    elif cmd == "all":
        sync()
        build()
    elif cmd == "unittests":
        compile_("pdfium_unittests")
        run([str(OUT / "pdfium_unittests"), f"--gtest_filter={argv[1] if len(argv) > 1 else '*'}"])
    else:
        sys.exit("usage: fork/build-linux.py sync | build | all | unittests [<filter>]")


if __name__ == "__main__":
    main(sys.argv[1:])
