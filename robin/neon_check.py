"""Fails unless the sample conversion is vectorised: `neon_check.py <llvm-objdump> <object>`. As neon_check.cmake."""

import subprocess
import sys

objdump, probe = sys.argv[1:]
said = subprocess.run(
    [objdump, "-d", probe], capture_output=True, check=True, text=True
).stdout
if "vcvt.s32.f32" not in said:
    sys.exit(f"{probe} holds no vcvt.s32.f32: the conversion is not vectorised")
