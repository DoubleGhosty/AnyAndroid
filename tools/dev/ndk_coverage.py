#!/usr/bin/env python3
"""What AnyAndroid's native host lacks of the NDK's platform libraries (ADR-009).

usage: python -I tools/dev/ndk_coverage.py <anyandroid.exe> <system.img> [-v] [library...]

Takes each library (libc, libm, libandroid...) from the system image, lists the C symbols it
exports to applications (not those of a *_PLATFORM, *_PRIVATE or *_APEX version, nor C++ ones),
builds with clang an empty shared object that imports them all, and lets `anyandroid native load`
say which ones the loader cannot find. -v names them. Nothing is kept from the image."""
import os
import re
import struct
import subprocess
import sys
import tempfile

LIBRARIES = ["libc", "libm", "libdl", "liblog", "libz", "libandroid", "libnativewindow", "libjnigraphics",
             "libEGL", "libGLESv1_CM", "libGLESv2", "libGLESv3", "libmediandk", "libaaudio", "libOpenSLES",
             "libOpenMAXAL", "libcamera2ndk", "libvulkan", "libbinder_ndk", "libamidi", "libsync"]
BOOTSTRAP = {"libc", "libm", "libdl"}  # links to an APEX's copies in /system/lib64
FUNC, OBJECT, IFUNC = 2, 1, 10


def exported(data):
    """{name: version} of an ELF64 library's defined global functions and variables."""
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]
    by_type = {s[1]: s for s in sections}

    def text(table, at):
        start = table[4] + at
        return data[start:data.index(b"\0", start)].decode()

    dynsym = by_type[11]
    strings = sections[dynsym[6]]
    versions = {}
    if 0x6FFFFFFD in by_type:  # SHT_GNU_verdef
        s = by_type[0x6FFFFFFD]
        at = s[4]
        while True:
            _, _, index, _, _, aux, following = struct.unpack_from("<HHHHIII", data, at)
            versions[index] = text(sections[s[6]], struct.unpack_from("<I", data, at + aux)[0])
            if not following:
                break
            at += following
    versym = by_type.get(0x6FFFFFFF)
    out = {}
    for i in range(1, dynsym[5] // 24):
        name, info, _, shndx = struct.unpack_from("<IBBH", data, dynsym[4] + 24 * i)
        if shndx == 0 or info >> 4 not in (1, 2) or info & 15 not in (FUNC, OBJECT, IFUNC):
            continue
        index = struct.unpack_from("<H", data, versym[4] + 2 * i)[0] & 0x7FFF if versym else 0
        out[text(strings, name)] = versions.get(index, "")
    return out


def main():
    args = [a for a in sys.argv[1:] if a != "-v"]
    if len(args) < 2:
        sys.exit(__doc__)
    exe, image, libraries = os.path.abspath(args[0]), os.path.abspath(args[1]), args[2:] or LIBRARIES
    clang = os.environ.get("CLANG", "clang")
    with tempfile.TemporaryDirectory() as tmp:
        for lib in libraries:
            path = "/system/lib64/%s%s.so" % ("bootstrap/" if lib in BOOTSTRAP else "", lib)
            real = os.path.join(tmp, lib + ".real.so")
            if subprocess.run([exe, "image", "cat", image, path, "--output", real], capture_output=True).returncode:
                print("%-16s absente de l'image" % lib)
                continue
            with open(real, "rb") as f:
                symbols = exported(f.read())
            names = sorted(n for n, v in symbols.items()
                           if not n.startswith("_Z") and n != v and not re.search("PLATFORM|PRIVATE|_APEX$", v))
            source, probe = os.path.join(tmp, lib + ".c"), os.path.join(tmp, "probe_%s.so" % lib)
            with open(source, "w") as f:
                f.writelines('extern char s%d[] __asm__("%s");\n' % (i, n) for i, n in enumerate(names))
                f.write("void* table[] = {%s};\n" % ", ".join("s%d" % i for i in range(len(names))))
            subprocess.run([clang, "--target=x86_64-linux-android34", "-shared", "-fPIC", "-nostdlib", "-fuse-ld=lld",
                            "-Wl,--unresolved-symbols=ignore-all", "-w", source, "-o", probe], check=True)
            run = subprocess.run([exe, "native", "load", probe], capture_output=True)
            said = set(re.findall(r"\w+", (run.stdout + run.stderr).decode("utf-8", "replace")))
            missing = [n for n in names if n in said]
            print("%-16s %4d symboles, %4d absents" % (lib, len(names), len(missing)))
            if "-v" in sys.argv and missing:
                print("  " + " ".join(missing))


if __name__ == "__main__":
    main()
