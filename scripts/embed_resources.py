#!/usr/bin/env python3
import sys
from pathlib import Path

out, data_psp, startdat = map(Path, sys.argv[1:4])

def array(name, path):
    data = path.read_bytes()
    lines = [f"inline constexpr unsigned char {name}[] = {{"]
    for i in range(0, len(data), 12):
        chunk = data[i:i+12]
        lines.append("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
    lines.append("};")
    lines.append(f"inline constexpr size_t {name}Size = sizeof({name});")
    return "\n".join(lines)

out.parent.mkdir(parents=True, exist_ok=True)
out.write_text("#pragma once\n\n#include <cstddef>\n\n" + array("kDataPsp", data_psp) + "\n\n" + array("kStartdatPng", startdat) + "\n")
