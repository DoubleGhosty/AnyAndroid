#!/usr/bin/env python3
"""Generates the bindings of android.opengl.GLES20 (and later GLES30, GLES31) natives over the host's
OpenGL (ADR-014), from their signatures in the real framework.jar, as android_opengl_GLES20.cpp
does by hand:

  python -I tools/dev/gen_gles.py <framework.jar> android.opengl.GLES20 runtime/framework-bridge/gles20_generated.inc

Each native becomes a NativeRegistry binding that calls the driver's function of the same name:
scalars as they are, an array and its offset through a checked copy (ArrayArg), a java.nio buffer
through NIOAccess (BufferArg), a String as UTF-8. The functions listed in MANUAL are written by
hand in framework_gles.cpp (strings returned, offsets passed as pointers, framebuffer 0, the
version strings, shaders without #version).
"""

import subprocess
import sys

MANUAL = {
    ("glGetString", "(I)Ljava/lang/String;"),
    ("glShaderSource", "(ILjava/lang/String;)V"),
    ("glGetShaderInfoLog", "(I)Ljava/lang/String;"),
    ("glGetProgramInfoLog", "(I)Ljava/lang/String;"),
    ("glGetShaderSource", "(I)Ljava/lang/String;"),
    ("glGetActiveAttrib", "(IILjava/nio/IntBuffer;Ljava/nio/IntBuffer;)Ljava/lang/String;"),
    ("glGetActiveAttrib", "(II[II[II)Ljava/lang/String;"),
    ("glGetActiveUniform", "(IILjava/nio/IntBuffer;Ljava/nio/IntBuffer;)Ljava/lang/String;"),
    ("glGetActiveUniform", "(II[II[II)Ljava/lang/String;"),
    ("glVertexAttribPointer", "(IIIZII)V"),
    ("glVertexAttribPointerBounds", "(IIIZILjava/nio/Buffer;I)V"),
    ("glDrawElements", "(IIII)V"),
    ("glBindFramebuffer", "(II)V"),
    ("glGetIntegerv", "(I[II)V"),
    ("glGetIntegerv", "(ILjava/nio/IntBuffer;)V"),
    ("_nativeClassInit", "()V"),
}

ELEMENT = {"I": 4, "F": 4, "Z": 1, "B": 1, "S": 2, "J": 8, "C": 2}


def parse(sig):
    """The parameter descriptors and the return descriptor of a method signature."""
    params, i = [], 1
    while sig[i] != ")":
        if sig[i] == "[":
            params.append(sig[i : i + 2])
            i += 2
        elif sig[i] == "L":
            j = sig.index(";", i)
            params.append(sig[i : j + 1])
            i = j + 1
        else:
            params.append(sig[i])
            i += 1
    return params, sig[i + 1 :]


def natives(jar, cls):
    out = subprocess.run([sys.executable, "-I", "tools/dev/jarapi.py", jar, "natives", cls], check=True,
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 4:
            yield parts[2], parts[3]


def binding(cls_desc, name, sig):
    params, ret = parse(sig)
    c_types, args, prologue, epilogue = [], [], [], []
    slot, i, k = 0, 0, 0
    while i < len(params):
        p = params[i]
        if p in ("I",):
            c_types.append("int32_t")
            args.append(f"a.i32({slot})")
            slot += 1
        elif p == "Z":
            c_types.append("uint8_t")
            args.append(f"uint8_t(a.z({slot}))")
            slot += 1
        elif p == "F":
            c_types.append("float")
            args.append(f"a.f32({slot})")
            slot += 1
        elif p == "J":
            c_types.append("int64_t")
            args.append(f"a.i64({slot})")
            slot += 2
        elif p.startswith("["):
            if i + 1 >= len(params) or params[i + 1] != "I":
                return None  # an array without its offset: not a GLES shape
            size = ELEMENT[p[1]]
            prologue.append(f"ArrayArg p{k}(rt, a.h({slot}), a.i32({slot + 1}), {size});")
            epilogue.append(f"p{k}.write_back();")
            c_types.append("void*")
            args.append(f"p{k}.ptr()")
            k += 1
            slot += 2
            i += 1
        elif p.startswith("Ljava/nio/"):
            prologue.append(f"BufferArg p{k}(rt, a.h({slot}));")
            c_types.append("void*")
            args.append(f"p{k}.ptr()")
            k += 1
            slot += 1
        elif p == "Ljava/lang/String;":
            prologue.append(f"std::string s{k} = a.h({slot}) != rt::kNull ? rt.string_utf8(a.h({slot})) : std::string();")
            c_types.append("const char*")
            args.append(f"s{k}.c_str()")
            k += 1
            slot += 1
        else:
            return None
        i += 1
    c_ret = {"V": "void", "I": "int32_t", "Z": "uint8_t", "F": "float"}.get(ret)
    if c_ret is None:
        return None
    call = f"f({', '.join(args)})"
    lines = [f'  r.bind(k, "{name}", "{sig}", [](Runtime& rt, NativeArgs& a) -> uint64_t {{',
             f"    using Fn = {c_ret} (*)({', '.join(c_types)});",
             f'    if (!gl::current_context()) return no_context("{name}");',
             f'    static GlProc<Fn> f("{name}");',
             "    if (!f) return no_function(rt, \"" + name + "\");"]
    lines += ["    " + p for p in prologue]
    if c_ret == "void":
        lines.append(f"    {call};")
        lines += ["    " + e for e in epilogue]
        lines.append("    return 0;")
    else:
        lines.append(f"    auto result = {call};")
        lines += ["    " + e for e in epilogue]
        wrap = {"int32_t": "rt::ret_int(result)", "uint8_t": "rt::ret_bool(result != 0)",
                "float": "rt::ret_float(result)"}[c_ret]
        lines.append(f"    return {wrap};")
    lines.append("  });")
    if not epilogue and not prologue:
        pass
    return "\n".join(lines)


def main():
    jar, cls, out = sys.argv[1:4]
    desc = "L" + cls.replace(".", "/") + ";"
    blocks, skipped = [], []
    for name, sig in natives(jar, cls):
        if (name, sig) in MANUAL:
            continue
        b = binding(desc, name, sig)
        if b is None:
            skipped.append(f"{name}{sig}")
            continue
        blocks.append(b)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"// Generated by tools/dev/gen_gles.py from {cls} of Android 17's framework.jar: do not edit.\n")
        f.write(f"// {len(blocks)} natives; written by hand in framework_gles.cpp: {len(MANUAL)}.\n")
        for s in skipped:
            f.write(f"// Not generated: {s}\n")
        f.write("\n".join(blocks))
        f.write("\n")
    print(f"{len(blocks)} générées, {len(skipped)} non générées : {skipped}")


if __name__ == "__main__":
    main()
