# StockZero source layout

`engine.cpp` is the single translation-unit entry point. It includes the `.inc` modules below in dependency order, so the normal build still compiles the complete engine into one executable without requiring a multi-file linker command.

- `core/types_attacks.inc` — shared types, bitboards, attack tables, Zobrist tables.
- `nnue/nnue_halfkp.inc` — HalfKP NNUE loader, accumulator operations, and evaluator; also includes the optional NNUE backends.
- `position/position_movegen.inc` — position/state representation, make/undo, legality, and move generation.
- `core/transposition.inc` — transposition table, limits, and shared search configuration.
- `search/search.inc` — PVS/alpha-beta search, move ordering, histories, threads, and root search.
- `search/mcts.inc` — MCTS nodes, expansion, selection, simulations, and root integration.
- `uci/uci.inc` — tuning, NNUE selection/loading, UCI commands, benchmark helpers.

Keep definitions in these fragments in their existing include order. They are intentionally `.inc` files rather than separately compiled `.cpp` files: the engine currently shares many internal types and functions across modules, and textual inclusion preserves that layout while keeping `g++ ... engine.cpp` as the build entry point.

Example build from the repository root:

```sh
g++ -O3 -march=native -std=c++17 -pthread engine.cpp -o engine
```
