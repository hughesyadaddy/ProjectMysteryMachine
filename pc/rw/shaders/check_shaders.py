#!/usr/bin/env python3
"""Validates every shader variant of gles3_shaders.inc with glslangValidator.

    python pc/rw/shaders/check_shaders.py [--glslang PATH] [--keep DIR]

Extracts the raw-string sources, prefixes them the way gpu_gles3.cpp does
(#version 320 es and 300 es, PC_* defines) and runs glslangValidator on each
vertex/fragment pair, linking them (-l). Exit code 0 when all pass.
"""
import argparse
import itertools
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MAX_BONES = 128  # must match PC_GLES3_MAX_BONES in gpu_gles3.cpp


def sources():
    text = open(os.path.join(HERE, "gles3_shaders.inc"), encoding="utf-8").read()
    found = dict(re.findall(r'static const char (\w+)\[\] = R"GLSL\((.*?)\)GLSL";', text, re.S))
    return found["kPcGles3VS"], found["kPcGles3FS"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--glslang", default=shutil.which("glslangValidator") or "glslangValidator")
    ap.add_argument("--keep", help="write the variant sources here")
    a = ap.parse_args()
    vs, fs = sources()
    out = a.keep or tempfile.mkdtemp(prefix="pcgles3_")
    os.makedirs(out, exist_ok=True)
    names = ["PC_TEX", "PC_FOG", "PC_ATEST", "PC_SKIN", "PC_MULTIVIEW"]
    fails = 0
    count = 0
    for version in ("320 es", "300 es"):
        for bits in itertools.product((0, 1), repeat=len(names)):
            defs = [n for n, b in zip(names, bits) if b]
            head = "#version %s\n" % version + "".join("#define %s 1\n" % d for d in defs)
            head += "#define PC_MAX_BONES %d\n" % MAX_BONES
            tag = (version.replace(" ", "") + "_" + "_".join(d[3:].lower() for d in defs)) or "plain"
            vp = os.path.join(out, tag + ".vert")
            fp = os.path.join(out, tag + ".frag")
            open(vp, "w").write(head + vs)
            open(fp, "w").write(head + fs)
            r = subprocess.run([a.glslang, "-l", vp, fp], capture_output=True, text=True)
            count += 1
            if r.returncode != 0:
                fails += 1
                print("FAIL", tag)
                print(r.stdout + r.stderr)
    print("%d/%d shader variants OK (%s)" % (count - fails, count, out))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
