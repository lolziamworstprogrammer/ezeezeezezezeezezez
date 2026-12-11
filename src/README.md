# StockZero source layout

StockZero is maintained as `.cpp` / `.h` module pairs and then amalgamated
into one standalone `engine.cpp` for easy distribution and the existing
single-file build workflow.

## Modules

- `core/types_attacks.cpp/.h` — shared types, bitboards, attack tables, and Zobrist data.
- `nnue/nnue_halfkp.cpp/.h` — HalfKP NNUE loading, accumulator operations, and evaluation.
- `position/position_movegen.cpp/.h` — position/state representation, make/undo, legality, and move generation.
- `core/transposition.cpp/.h` — transposition table, search limits, and shared search configuration.
- `search/search.cpp/.h` — PVS/alpha-beta search, move ordering, histories, threads, and root search.
- `search/mcts.cpp/.h` — MCTS nodes, expansion, selection, simulations, and root integration.
- `uci/uci.cpp/.h` — tuning, NNUE selection/loading, UCI commands, and benchmark helpers.

Supporting files:
- `engine_preamble.h` — standard/platform includes and optional backend setup.
- `main.cpp` — executable entry point.
- `amalgamate.py` — embeds the modules into the root `engine.cpp`.

## Generate and build

From the repository root:

```sh
python src/amalgamate.py
g++ -O3 -march=native -std=c++17 -pthread engine.cpp -o engine
```

The module implementations currently share internal engine types and globals.
They are therefore source modules for the amalgamation step, not independent
translation units yet. The matching headers mark module boundaries for future
API extraction. The generated `engine.cpp` embeds every implementation in
dependency order, so the executable still builds from one source file.
