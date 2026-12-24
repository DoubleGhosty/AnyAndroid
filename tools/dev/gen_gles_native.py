#!/usr/bin/env python3
"""Generates runtime/framework-bridge/gles_native_generated.inc: the functions libGLESv2.so,
libGLESv3.so and libGLESv1_CM.so give to native code (gles_native.cpp), one AA_GL line each.

usage: python -I tools/dev/gen_gles_native.py <framework.jar> <GL include dir>

The names are those android.opengl.GLES* binds in the real framework.jar (the whole of OpenGL ES
1.1 to 3.2), with the extension functions engines import by name; the prototypes come from
the Khronos headers of the toolchain (gl.h, glcorearb.h, glext.h: C:/msys64/ucrt64/include/GL).
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "runtime/framework-bridge/gles_native_generated.inc"
CLASSES = ["GLES10", "GLES10Ext", "GLES11", "GLES11Ext", "GLES20", "GLES30", "GLES31", "GLES31Ext", "GLES32"]
# What the bindings do not name, or name otherwise.
MORE = """glGetShaderSource glMapBufferRange glGetBufferPointerv glDebugMessageCallback glGetDebugMessageLog
glGenVertexArraysOES glBindVertexArrayOES glDeleteVertexArraysOES glIsVertexArrayOES glMapBufferOES glUnmapBufferOES
glGetBufferPointervOES glDiscardFramebufferEXT glDrawArraysInstancedEXT glDrawElementsInstancedEXT
glVertexAttribDivisorEXT glDrawArraysInstancedANGLE glDrawElementsInstancedANGLE glVertexAttribDivisorANGLE
glTexStorage2DEXT glTexStorage3DEXT glObjectLabelKHR glGetObjectLabelKHR glPushDebugGroupKHR glPopDebugGroupKHR
glDebugMessageControlKHR glDebugMessageInsertKHR glDebugMessageCallbackKHR glGetDebugMessageLogKHR
glCopyImageSubDataEXT glCopyImageSubDataOES glGetSynciv glBlendBarrierKHR""".split()
# Written by hand in gles_native.cpp: a function pointer of the application is called back.
MANUAL = {"glDebugMessageCallback", "glDebugMessageCallbackKHR"}
# Prototypes no desktop header has under this name.
OTHERS = {
    "glPrimitiveBoundingBox": ("void", "GLfloat minX, GLfloat minY, GLfloat minZ, GLfloat minW, "
                                       "GLfloat maxX, GLfloat maxY, GLfloat maxZ, GLfloat maxW"),
    "glBlendBarrier": ("void", "void"),
    "glDiscardFramebufferEXT": ("void", "GLenum target, GLsizei numAttachments, const GLenum *attachments"),
}
TYPES = {"GLenum": "uint32_t", "GLbitfield": "uint32_t", "GLuint": "uint32_t", "GLint": "int32_t", "GLsizei": "int32_t",
         "GLfixed": "int32_t", "GLclampx": "int32_t", "GLboolean": "uint8_t", "GLubyte": "uint8_t", "GLbyte": "int8_t",
         "GLshort": "int16_t", "GLushort": "uint16_t", "GLfloat": "float", "GLclampf": "float", "GLdouble": "double",
         "GLchar": "char", "GLcharARB": "char", "GLintptr": "intptr_t", "GLsizeiptr": "intptr_t", "GLint64": "int64_t",
         "GLuint64": "uint64_t", "GLsync": "void*", "GLvoid": "void", "GLhalfNV": "uint16_t"}


def prototypes(include):
    found = {}
    for header in ("gl.h", "glcorearb.h", "glext.h"):
        text = (Path(include) / header).read_text(encoding="utf-8", errors="replace")
        for m in re.finditer(r"(?:GLAPI|WINGDIAPI)\s+([\w\s\*]+?)\s*APIENTRY\s+(gl\w+)\s*\(([^)]*)\)\s*;", text):
            found.setdefault(m.group(2), (m.group(1).strip(), m.group(3).strip()))
    return found


def names(jar):
    out = set()
    for cls in CLASSES:
        run = subprocess.run([sys.executable, "-I", str(ROOT / "tools/dev/jarapi.py"), jar, "natives", "android.opengl." + cls],
                             capture_output=True, text=True, encoding="utf-8", check=True).stdout
        for line in run.splitlines():
            parts = line.split()
            if len(parts) >= 4 and parts[2].startswith("gl"):
                out.add(re.sub("Bounds$", "", parts[2]))
    return out


def prototype(name, protos):
    base = re.sub("(OES|EXT|KHR|ANGLE)$", "", name)
    for candidate in (name, base, base + "OES", base + "ARB", base + "EXT", base + "KHR"):
        if candidate in OTHERS:
            return OTHERS[candidate]
        if candidate in protos:
            return protos[candidate]
    return None


def c_type(text):
    return re.sub(r"\bGL\w+\b", lambda m: TYPES[m.group(0)], text).replace(" *", "*").strip()


def main(jar, include):
    protos = prototypes(include)
    lines, missing = [], []
    for name in sorted(names(jar) | set(MORE)):
        if name in MANUAL:
            continue
        proto = prototype(name, protos)
        if proto is None:
            missing.append(name)
            continue
        params, args = [], []
        if proto[1] not in ("", "void"):
            for i, p in enumerate(proto[1].split(",")):
                m = re.fullmatch(r"\s*(.*?)(\w+)?(\[\d*\])?\s*", p.strip(), re.S)
                kind = m.group(1).strip()
                if not kind:  # a type without a name
                    kind = m.group(2)
                params.append(f"{c_type(kind + ('*' if m.group(3) else ''))} a{i}")
                args.append(f"a{i}")
        lines.append(f"AA_GL({c_type(proto[0])}, {name}, ({', '.join(params)}), ({', '.join(args)}))")
    OUT.write_text("// Generated by tools/dev/gen_gles_native.py: do not edit.\n" + "\n".join(lines) + "\n",
                   encoding="utf-8", newline="\n")
    print(f"{len(lines)} functions; without a prototype: {missing}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
