#pragma once

// PVS/alpha-beta search, move ordering, histories, threads, and root search.
//
// StockZero currently uses a generated single-translation-unit build. The
// implementation in the matching .cpp is embedded in engine.cpp by
// amalgamate.py so shared internal engine types remain visible without a
// risky ABI refactor. This header marks the module boundary for future API
// extraction; do not compile the module .cpp as an independent translation unit yet.
