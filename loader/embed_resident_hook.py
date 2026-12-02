#!/usr/bin/env python3
"""Embed the fixed-address resident hook binary into the EE loader."""
from pathlib import Path

here = Path(__file__).resolve().parent
data = (here / "resident_hook.bin").read_bytes()
rows = [", ".join(f"0x{x:02x}" for x in data[i:i + 12])
        for i in range(0, len(data), 12)]
(here / "resident_hook_bin.h").write_text(
    "#ifndef __resident_hook__\n#define __resident_hook__\n\n"
    f"unsigned int size_resident_hook = {len(data)};\n"
    "unsigned char resident_hook[] __attribute__((aligned(16))) = {\n    "
    + ",\n    ".join(rows) + "\n};\n\n#endif\n")
