#!/usr/bin/env python3
"""Generates the bindings of android.opengl.GLES20 (and later GLES30, GLES31) natives over the host's
OpenGL (ADR-014), from their signatures in the real framework.jar, as android_opengl_GLES20.cpp
does by hand:

  python -I tools/dev/gen_gles.py <framework.jar> <AOSP's core/jni directory>

(the directory holds android_opengl_GLES10.cpp ... of frameworks/base at the tag android-17.0.0_r1;
every gles*_generated.inc is written again). Each native becomes a NativeRegistry binding that
calls the driver's function of the same name: scalars as they are, an array and its offset or a
typed java.nio buffer through a checked argument (ArrayArg, ItemsArg), an untyped java.nio.Buffer as
its bytes (BufferArg), a String as UTF-8. The checks (null, negative offset, elements needed, their
exceptions and messages) are the ones AOSP's binding of the same signature makes, read in its
source. The functions listed in MANUAL are written by hand in framework_gles.cpp (strings returned,
offsets passed as pointers, framebuffer 0, the version strings, shaders without #version).
"""

import os
import re
import subprocess
import sys

CLASSES = ["GLES10", "GLES11", "GLES10Ext", "GLES11Ext", "GLES20", "GLES30", "GLES31", "GLES31Ext", "GLES32"]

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
    # GLES30, written by hand: mapped buffers, String arrays.
    ("glMapBufferRange", "(IIII)Ljava/nio/Buffer;"),
    ("glGetBufferPointerv", "(II)Ljava/nio/Buffer;"),
    ("glUnmapBuffer", "(I)Z"),
    ("glTransformFeedbackVaryings", "(I[Ljava/lang/String;I)V"),
    ("glGetUniformIndices", "(I[Ljava/lang/String;[II)V"),
    ("glGetUniformIndices", "(I[Ljava/lang/String;Ljava/nio/IntBuffer;)V"),
    ("glVertexAttribIPointerBounds", "(IIIILjava/nio/Buffer;I)V"),
    ("glFenceSync", "(II)J"),
    ("glGetStringi", "(II)Ljava/lang/String;"),
    ("glGetActiveUniformBlockName", "(II)Ljava/lang/String;"),
    ("glGetTransformFeedbackVarying", "(IILjava/nio/IntBuffer;Ljava/nio/IntBuffer;)Ljava/lang/String;"),
    ("glGetTransformFeedbackVarying", "(II[II[II)Ljava/lang/String;"),
    ("glGetTransformFeedbackVarying", "(IIILjava/nio/IntBuffer;Ljava/nio/IntBuffer;Ljava/nio/IntBuffer;B)V"),
}

# Offsets whose Buffer form is in another class (GLES20's glReadPixels) or another name.
EXTRA_OFFSETS = {
    ("glReadPixels", "(IIIIIII)V"): {6},
    ("glVertexAttribIPointer", "(IIIII)V"): {4},
}

ELEMENT = {"I": 4, "F": 4, "Z": 1, "B": 1, "S": 2, "J": 8, "C": 2}

# Buffers of counted elements, and their size; java.nio.Buffer is a block of bytes (pixels, vertices).
ITEMS = {"Ljava/nio/IntBuffer;": 4, "Ljava/nio/FloatBuffer;": 4, "Ljava/nio/LongBuffer;": 8, "Ljava/nio/ShortBuffer;": 2,
         "Ljava/nio/ByteBuffer;": 1}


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
    desc = "L" + cls.replace(".", "/") + ";"
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[0] == desc:  # jarapi.py answers for GLES11Ext too when asked GLES11
            yield parts[2], parts[3]


def offset_positions(name, sig, all_sigs):
    """The int parameters that are byte offsets into a bound buffer object: those where another
    overload of the same function has a java.nio buffer at the same position (glReadPixels,
    glTexImage3D, glDrawElementsInstanced... in their PBO or element-buffer forms)."""
    params, _ = parse(sig)
    out = set(EXTRA_OFFSETS.get((name, sig), ()))
    for other in all_sigs.get(name, ()):
        if other == sig:
            continue
        o, _ = parse(other)
        if len(o) != len(params):
            continue
        for k, (p, q) in enumerate(zip(params, o)):
            if p == "I" and q.startswith("Ljava/nio/"):
                out.add(k)
    return out


def split_params(text):
    """The names of a JNI function's parameters after JNIEnv and jobject."""
    return [p.split()[-1].lstrip("*") for p in text.split(",")][2:]


def aosp_checks(source, constants):
    """What each native of an AOSP binding checks: {(name, signature): {parameter name: rule}} and
    the names of its parameters. A rule has null and offset (messages, or absent), needed (a C++
    expression over the generated lambda's arguments, or absent) with its message and exception,
    and writes (the array is written back)."""
    text = open(source, encoding="utf-8").read()
    functions = {}
    for m in re.finditer(r"^(android_gl\w+)\s*\n?\s*\((JNIEnv[^)]*)\) \{\n(.*?)^\}", text, re.M | re.S):
        functions[m.group(1)] = (split_params(m.group(2)), m.group(3))
    out = {}
    for name, sig, function in re.findall(r'\{"(\w+)", "([^"]+)", \(void \*\) (\w+) \}', text):
        if function not in functions:
            continue
        params, body = functions[function]
        rules = {}
        if refusal := re.fullmatch(r"\s*jniThrowException\(_env, \"java/lang/UnsupportedOperationException\",\s*\"([^\"]*)\"\);"
                                   r"(\s*return [^;]*;)?\s*", body):
            out[name, sig] = (params, {"refused": refusal.group(1)})
            continue
        shared_get = re.search(r"\b(get|getarray)<", body)
        for p in params:
            if not p.endswith(("_ref", "_buf")):
                continue
            base, rule = p[:-4], {}
            is_array = p.endswith("_ref")
            null = re.search(r"if \(!" + p + r"\) \{.*?_exceptionMessage = \"([^\"]*)\"", body, re.S)
            if null:
                rule["null"] = null.group(1)
            if shared_get:  # the get<> and getarray<> templates of glGetIntegerv and its like
                if is_array:
                    rule["null"], rule["offset"] = "params == null", "offset < 0"
                rule.update(needed=("get", None), writes=True, items=not is_array,
                            message="length - offset < needed" if is_array else "remaining() < needed")
                rules[p] = rule
                continue
            if is_array:
                offset = params[params.index(p) + 1]
                rule["offset"] = f"{offset} < 0"
                left = re.search(r"(\w+) = _env->GetArrayLength\(" + p + r"\) - ", body)
                rule["writes"] = re.search(
                    r"Release\w+ArrayElements\(" + p + r",[^;]*_exception \? JNI_ABORT: ?0\)", body) is not None
            else:
                left = re.search(r"getPointer\(_env, " + p + r", [^;]*?, &(\w+), ", body)
                rule["writes"] = re.search(r"JNI_ABORT : 0\)|JNI_FALSE : JNI_TRUE\)", body) is not None
            check = left and re.search(
                r"if \(" + left.group(1) + r" < (.+?)\) \{\s*_exception = 1;\s*_exceptionType = \"([^\"]*)\";\s*"
                r"_exceptionMessage = \"([^\"]*)\"", body)
            if check:
                rule["message"], rule["exception"] = check.group(3), check.group(2)
                rule["needed"] = ("expression", check.group(1))
                if check.group(1) == "_needed":
                    rule["needed"] = ("switch", switch_cases(body, constants))
            rules[p] = rule
        out[name, sig] = (params, rules)
    return out


def switch_cases(body, constants):
    """[(value, elements)] and the default of the switch over pname that sets _needed."""
    cases, default, pending = [], 1, []
    for line in body[body.index("switch (pname)") :].splitlines():
        if m := re.match(r"\s*case (\w+):", line):
            if m.group(1) in constants:
                pending.append(constants[m.group(1)])
            else:
                print(f"  constante absente du jar : {m.group(1)}")
        elif re.match(r"\s*default:", line):
            pending = None
        elif m := re.match(r"\s*_needed = (\d+);", line):
            if pending is None:
                return cases, int(m.group(1))
            cases += [(v, int(m.group(1))) for v in pending]
            pending = []
    return cases, default


def c_string(text):
    return "nullptr" if text is None else '"' + text + '"'


# Parameters of AOSP's functions that count elements: they bound what the driver may touch where
# AOSP checks nothing (at most 16 elements each, a 4x4 matrix).
COUNTS = re.compile(r"(n|count|\w+Count|bufSize|maxcount|numAttachments|num\w*)$")


def binding(cls, name, sig, offsets, aosp):
    params, ret = parse(sig)
    names, rules = aosp.get((name, sig), (None, {}))
    if names is not None and len(names) != len(params):
        names, rules = None, {}  # a String[]: not generated below
    if "refused" in rules:
        return (f'  r.bind(k, "{name}", "{sig}", [](Runtime& rt, NativeArgs&) -> uint64_t {{\n'
                f'    rt.throw_new("Ljava/lang/UnsupportedOperationException;", "{rules["refused"]}");\n'
                '  }, S::kUnsupported, "refusée par AOSP aussi");')
    slots, slot = [], 0
    for p in params:
        slots.append(slot)
        slot += 2 if p in "JD" else 1

    def value_of(parameter):
        return f"int64_t(a.i32({slots[names.index(parameter)]}))"

    def rule_of(i):
        """The C++ ArgRule of parameter i."""
        rule = rules.get(names[i], {}) if names else {}
        needed, guard = "0", "0"
        kind, what = rule.get("needed", (None, None))
        if kind == "expression":
            needed = re.sub(r"[A-Za-z_]\w*", lambda m: value_of(m.group(0)), what)
        elif kind == "switch":
            cases = ", ".join(f"{{0x{v:04X}, {n}}}" for v, n in what[0])
            needed = f"needed_of({value_of('pname')}, {{{cases}}}, {what[1]})"
        elif kind == "get":
            needed = f"needed_by_get({value_of('pname')}, {'true' if cls in ('GLES10', 'GLES11') else 'false'})"
        if kind != "expression" and names:
            counts = [n for n, p in zip(names, params) if p == "I" and COUNTS.fullmatch(n)]
            if counts:
                guard = "std::max<int64_t>({0, " + ", ".join(value_of(n) for n in counts) + "})"
        fields = [c_string(rule.get("null")), c_string(rule.get("offset")), needed, c_string(rule.get("message")), guard]
        flags = [f".{f} = true" for f, on in (("writes", rule.get("writes", not names)),
                                              ("out_of_bounds", "ArrayIndex" in rule.get("exception", "")),
                                              ("items", rule.get("items", False))) if on]
        text = ["null", "offset", "needed", "message", "guard"]
        return "{" + ", ".join([f".{t} = {f}" for t, f in zip(text, fields) if f not in ("0", "nullptr")] + flags) + "}"

    # AOSP's "Bounds" natives give the driver's vertex pointers the buffer's size, which only
    # Android's own software renderer read: the driver's function has neither the suffix nor it.
    pointer = name.endswith("Bounds")
    driver = name[: -len("Bounds")] if pointer else name
    c_types, args, prologue, epilogue = [], [], [], []
    i, k = 0, 0
    while i < len(params):
        p, slot = params[i], slots[i]
        if pointer and i == len(params) - 1:
            break
        if p == "I" and i in offsets:
            c_types.append("const void*")
            args.append(f"reinterpret_cast<const void*>(intptr_t(a.i32({slot})))")
        elif p == "I":
            c_types.append("int32_t")
            args.append(f"a.i32({slot})")
        elif p == "Z":
            c_types.append("uint8_t")
            args.append(f"uint8_t(a.z({slot}))")
        elif p == "F":
            c_types.append("float")
            args.append(f"a.f32({slot})")
        elif p == "J":
            c_types.append("int64_t")
            args.append(f"a.i64({slot})")
        elif p.startswith("[") or p.startswith("Ljava/nio/"):
            if p.startswith("["):
                if i + 1 >= len(params) or params[i + 1] != "I":
                    return None  # an array without its offset: not a GLES shape
                prologue.append(f"ArrayArg p{k}(rt, a.h({slot}), a.i32({slot + 1}), {ELEMENT[p[1]]}, {rule_of(i)});")
                i += 1
            elif pointer:
                prologue.append(f"VertexPointerArg p{k}(rt, a.h({slot}), vertex_slot(\"{driver}\"));")
            elif p in ITEMS:
                prologue.append(f"ItemsArg p{k}(rt, a.h({slot}), {ITEMS[p]}, {rule_of(i)});")
            else:
                prologue.append(f"BufferArg p{k}(rt, a.h({slot}), {rule_of(i)});")
            if "writes = true" in prologue[-1] and not prologue[-1].startswith("BufferArg"):
                epilogue.append(f"p{k}.write_back();")
            c_types.append("void*")
            args.append(f"p{k}.ptr()")
            k += 1
        elif p == "Ljava/lang/String;":
            prologue.append(f"std::string s{k} = a.h({slot}) != rt::kNull ? rt.string_utf8(a.h({slot})) : std::string();")
            c_types.append("const char*")
            args.append(f"s{k}.c_str()")
            k += 1
        else:
            return None
        i += 1
    c_ret = {"V": "void", "I": "int32_t", "Z": "uint8_t", "F": "float"}.get(ret)
    if c_ret is None:
        return None
    call = f"f({', '.join(args)})"
    lines = [f'  r.bind(k, "{name}", "{sig}", [](Runtime& rt, NativeArgs& a) -> uint64_t {{',
             f"    using Fn = {c_ret} (*)({', '.join(c_types)});",
             f'    if (!gl::current_context()) return no_context("{driver}");',
             f'    static GlProc<Fn> f("{driver}");',
             "    if (!f) return no_function(rt, \"" + driver + "\");"]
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
    return "\n".join(lines)


def int_constants(jar):
    """GL_* names and values, from the static int fields of the classes."""
    out = {}
    for cls in CLASSES:
        text = subprocess.run([sys.executable, "-I", "tools/dev/jarapi.py", jar, "fields", f"android.opengl.{cls}"],
                              check=True, capture_output=True, text=True).stdout
        for name, value in re.findall(r"(GL_\w+) I = (-?\d+)", text):
            out[name] = int(value) & 0xFFFFFFFF
    return out


def generate(jar, cls, aosp_dir, constants, out):
    blocks, skipped, unknown = [], [], []
    found = list(natives(jar, f"android.opengl.{cls}"))
    aosp = aosp_checks(os.path.join(aosp_dir, f"android_opengl_{cls}.cpp"), constants)
    all_sigs = {}
    for name, sig in found:
        all_sigs.setdefault(name, []).append(sig)
    for name, sig in found:
        if (name, sig) in MANUAL:
            continue
        b = binding(cls, name, sig, offset_positions(name, sig, all_sigs), aosp)
        if b is None:
            skipped.append(f"{name}{sig}")
            continue
        if (name, sig) not in aosp and re.search(r"\[|java/nio", sig):
            unknown.append(f"{name}{sig}")
        blocks.append(b)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"// Generated by tools/dev/gen_gles.py from android.opengl.{cls} of Android 17's framework.jar and the\n")
        f.write(f"// checks of AOSP's android_opengl_{cls}.cpp (android-17.0.0_r1): do not edit. {len(blocks)} natives.\n")
        for s in skipped:
            f.write(f"// Not generated: {s}\n")
        f.write("\n".join(blocks))
        f.write("\n")
    print(f"{cls} : {len(blocks)} générées, {len(skipped)} non générées, sans vérification lue : {unknown}")


def main():
    jar, aosp_dir = sys.argv[1:3]
    constants = int_constants(jar)
    for cls in CLASSES:
        generate(jar, cls, aosp_dir, constants, f"runtime/framework-bridge/{cls.lower()}_generated.inc")


if __name__ == "__main__":
    main()
