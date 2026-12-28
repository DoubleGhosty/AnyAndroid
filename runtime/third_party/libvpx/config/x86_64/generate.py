#!/usr/bin/env python3
"""Writes config/x86_64: libvpx's own x86_64 configuration without its assembly.

  python generate.py <libvpx sources> <symbols>

<symbols>: the names, one per line, that the x86 sources of CMakeLists.txt define (`nm`, type T).
Android's config/x86_64/*_rtcd.h says which version of each function a processor gets, but most of them
are .asm files, which need nasm. From its lines, this keeps the versions written in C with intrinsics; a
function that has none stays the C one, as in config/generic.
"""
import pathlib
import re
import sys

sources, symbols = pathlib.Path(sys.argv[1]), set(open(sys.argv[2]).read().split())
here = pathlib.Path(__file__).resolve().parent


def write(name, text):
    (here / name).write_bytes(text.encode())


for name in ("vp8_rtcd.h", "vp9_rtcd.h", "vpx_dsp_rtcd.h", "vpx_scale_rtcd.h"):
    full = (sources / "config/x86_64" / name).read_text()
    text = (sources / "config/generic" / name).read_text()
    setup = []
    for function in re.findall(r"^#define (\w+) \1_c$", text, re.M):
        fixed = re.search(rf"^#define {function} {function}_(\w+)$", full, re.M)
        choices = re.findall(rf"^    (?:if \((flags & \w+)\) )?{function} = {function}_(\w+);$", full, re.M)
        if fixed and fixed[1] != "c":
            choices = [("", fixed[1])]
        kept = [(flag, version) for flag, version in choices if f"{function}_{version}" in symbols]
        if not kept:
            continue
        prototypes = "".join(re.search(rf"^.*\b{function}_{version}\(.*\);$", full, re.M)[0] + "\n" for _, version in kept)
        if not kept[0][0] and len(kept) == 1:
            choice = f"#define {function} {function}_{kept[0][1]}"
        else:
            pointer = re.search(rf"^RTCD_EXTERN .*\(\*{function}\).*$", full, re.M)[0]
            choice = pointer
            if kept[0][0]:
                setup.append(f"    {function} = {function}_c;")
            setup += [f"    {f'if ({flag}) ' if flag else ''}{function} = {function}_{version};" for flag, version in kept]
        text = text.replace(f"#define {function} {function}_c\n", prototypes + choice + "\n")
    if setup:
        text, n = re.subn(r"static void setup_rtcd_internal\(void\)\n\{\n",
                          "static void setup_rtcd_internal(void)\n{\n    int flags = x86_simd_caps();\n\n"
                          + "\n".join(setup) + "\n", text)
        assert n == 1
        text = text.replace("#ifdef RTCD_C\n", '#ifdef RTCD_C\n#include "vpx_ports/x86.h"\n')
    write(name, text)

config = (sources / "config/generic/vpx_config.h").read_text()
for key in ("VPX_ARCH_X86_64", "HAVE_SSE", "HAVE_SSE2", "HAVE_SSE3", "HAVE_SSSE3", "HAVE_SSE4_1", "HAVE_AVX", "HAVE_AVX2",
            "CONFIG_RUNTIME_CPU_DETECT"):
    config, n = re.subn(rf"^#define {key} 0$", f"#define {key} 1", config, flags=re.M)
    assert n == 1, key
write("vpx_config.h", config)
write("vpx_version.h", (sources / "config/generic/vpx_version.h").read_text())
