"""Fails unless a program holds ThreadSanitizer's runtime: `tsan_linked.py <llvm-nm> <program>`. As tsan_linked.cmake."""

import subprocess
import sys

nm, program = sys.argv[1:]
if (
    "__tsan"
    not in subprocess.run(
        [nm, program], capture_output=True, check=True, text=True
    ).stdout
):
    sys.exit(f"{program} has no __tsan symbols: it is not built with ThreadSanitizer")
