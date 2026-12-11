#pragma once

// Tuning, NNUE selection/loading, UCI commands, and benchmark helpers.
//
// StockZero currently uses a generated single-translation-unit build. The
// matching .cpp implementation is embedded in engine.cpp by amalgamate.py.
// This header marks the module boundary for future API extraction. The .cpp
// is not yet intended to compile as an independent translation unit because
// engine internals are shared across modules.
