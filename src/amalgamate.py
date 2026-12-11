#!/usr/bin/env python3
"""Generate the standalone StockZero engine.cpp from modular source files.

Run from the repository root:
    python src/amalgamate.py

Then build the generated single translation unit:
    g++ -O3 -march=native -std=c++17 -pthread engine.cpp -o engine
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PREAMBLE = ROOT / "src" / "engine_preamble.h"
FOOTER = ROOT / "src" / "main.cpp"
OUTPUT = ROOT / "engine.cpp"
MODULES = [
    "src/core/types_attacks.cpp",
    "src/nnue/nnue_halfkp.cpp",
    "src/position/position_movegen.cpp",
    "src/core/transposition.cpp",
    "src/search/search.cpp",
    "src/search/mcts.cpp",
    "src/uci/uci.cpp",
]

def main():
    parts = [PREAMBLE.read_text(encoding="utf-8").rstrip(), ""]
    for relative in MODULES:
        path = ROOT / relative
        parts.extend([
            f"// ===== BEGIN {relative} =====",
            path.read_text(encoding="utf-8").rstrip(),
            f"// ===== END {relative} =====",
            "",
        ])
    parts.append(FOOTER.read_text(encoding="utf-8").rstrip())
    OUTPUT.write_text("\n".join(parts) + "\n", encoding="utf-8")
    print(f"Generated engine.cpp from {len(MODULES)} source modules.")

if __name__ == "__main__":
    main()
