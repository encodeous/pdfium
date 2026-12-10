#!/usr/bin/env python3
"""Runs a tool of wasi-sdk in place of the one of the Linux x64 build, for the wasm32 toolchain (fork/wasm/BUILD.gn).

  <tool> <arguments of the Linux build>

Each tool in fork/wasm (clang, clang++, llvm-ar, llvm-readelf, llvm-nm) is a link to this file, which runs the tool
of its name.

A compile drops the flags of the x64 target and of its sysroot, and the x86 SIMD paths of zlib and libjpeg-turbo.
It adds the target wasm32-wasip1, the sysroot of wasi-sdk, and the wasm exceptions that setjmp in libjpeg-turbo needs.
An object of x86 code only (SKIP) compiles empty, and an archive leaves out each object that is not wasm, such as
those of nasm. WASI_SDK_PATH names wasi-sdk; by default it is wasi-sdk/ in the gclient root.
"""
import os
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[2]
SDK = Path(os.environ.get("WASI_SDK_PATH", SRC.parent / "wasi-sdk"))

# The defines of x86 SIMD, which wasm32 leaves out.
DROP_DEFINES = {"-DWITH_SIMD", "-DADLER32_SIMD_SSSE3", "-DX86_NOT_WINDOWS", "-DDEFLATE_SLIDE_HASH_SSE2",
                "-DCRC32_SIMD_SSE42_PCLMUL", "-DINFLATE_CHUNK_READ_64LE", "-DDEFLATE_CHUNK_WRITE_64LE"}
# Flags of the x64 target, of hardening and of Chromium's own clang, which the clang of wasi-sdk lacks or refuses.
DROP_PREFIX = ("-m", "--target", "--sysroot", "-fsanitize", "-fno-sanitize", "-fstack-protector", "-fcf-protection",
               "-fcrash-diagnostics", "-ffile-compilation-dir", "-fdebug", "-fprofile", "-fcomplete-member-pointers",
               "-flto", "-fsplit-lto", "-fwhole-program-vtables", "-W", "-Xclang", "-fcolor",
               "-ftrivial-auto-var-init", "-fexperimental", "-fuse-ctor-homing", "-funwind-tables",
               "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-fasynchronous-unwind-tables",
               "-gsimple-template-names", "-g", "-fPIC", "-fstrict-vtable", "-fstack-clash",
               "-fextend-variable-liveness", "-fbracket-depth", "-fno-assume-unique-vtables",
               "-fsafe-buffer-usage-suggestions", "-fno-hidden-weak-vtables", "-fno-lifetime-dse", "-nostdinc++")
# The objects of x86 code only, by the start of their path.
SKIP = ("obj/third_party/libjpeg_turbo/simd", "obj/third_party/zlib/zlib_adler32_simd",
        "obj/third_party/zlib/zlib_crc32_simd", "obj/third_party/abseil-cpp/absl/debugging/")
# The pairs whose value goes with them.
PAIRS = ("-mllvm", "-Xclang", "-arch", "-target")
# What a wasm32 build of some libraries sets, by the start of the path of their objects.
EXTRA = {"obj/third_party/icu/": ["-DU_HAVE_MMAP=0", "-DU_HAVE_TZSET=0", "-DU_HAVE_TZNAME=0", "-DU_HAVE_TIMEZONE=0"],
         "obj/core/fxcrt/": ["-D_WASI_EMULATED_MMAN"]}


def compile_args(tool, args):
    kept = [str(SDK / "bin" / tool), "--target=wasm32-wasip1", f"--sysroot={SDK / 'share' / 'wasi-sysroot'}", "-w",
            "-mllvm", "-wasm-enable-sjlj", "-mexception-handling"]
    out = ""
    i = 0
    while i < len(args):
        a = args[i]
        if a in PAIRS:
            i += 2
            continue
        if a == "-o":
            out = args[i + 1]
        if a in DROP_DEFINES or a.startswith(("-DCR_", "-D_FORTIFY_SOURCE")):
            pass
        elif a == "-DINFLATE_CHUNK_SIMD_SSE2":
            kept.append("-DINFLATE_CHUNK_GENERIC")
        elif a.startswith(DROP_PREFIX) and not a.startswith(("-MMD", "-MF", "-MD")):
            pass
        else:
            kept.append(a)
        i += 1
    for prefix, flags in EXTRA.items():
        if out.startswith(prefix):
            kept += flags
    if out.startswith(SKIP):
        source = next(a for a in kept if a.endswith((".c", ".cc", ".cpp")))
        kept[kept.index(source)] = "/dev/null"
        kept[1:1] = ["-x", "c" if source.endswith(".c") else "c++"]
    return kept


def archive_args(args):
    """Leaves out of the response file of an archive each object that is not wasm."""
    for a in args:
        if a.startswith("@"):
            rsp = Path(a[1:])
            objects = rsp.read_text().split()
            wasm = [o for o in objects if Path(o).read_bytes()[:4] == b"\0asm"]
            rsp.write_text(" ".join(wasm))
    return args


def main():
    tool, args = Path(sys.argv[0]).name, sys.argv[1:]
    if tool in ("clang", "clang++"):
        command = compile_args(tool, args)
    elif tool == "llvm-ar":
        command = [str(SDK / "bin" / tool), *archive_args(args)]
    else:
        command = [str(SDK / "bin" / tool), *args]
    os.execv(command[0], command)


if __name__ == "__main__":
    main()
