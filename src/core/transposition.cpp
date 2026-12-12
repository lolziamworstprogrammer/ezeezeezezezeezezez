// Transposition table, search limits, and shared search configuration.
// Compiled into the single engine translation unit by ../amalgamate.py.
struct TTData { Move move; Value score, eval; int depth, bound; bool pv; };
struct TTable {
    struct E { std::atomic<U64> k, d; };
    struct Cl { E e[4]; };
    Cl* t = nullptr; size_t n = 0; unsigned gen = 0;
    static void* amalloc(size_t sz) {
#ifdef _WIN32
        return _aligned_malloc(sz, 64);
#else
        void* p = nullptr; return posix_memalign(&p, 64, sz) ? nullptr : p;
#endif
    }
    static void afree(void* p) {
#ifdef _WIN32
        _aligned_free(p);
#else
        free(p);
#endif
    }
    void release() {
        if (!t) return;
        for (size_t i = 0; i < n; ++i)
            t[i].~Cl();
        afree(t);
        t = nullptr;
        n = 0;
    }
    ~TTable() { release(); }
    void resize(size_t mb) {
        release();
        n = std::max<size_t>(1, mb * 1024 * 1024 / sizeof(Cl));
        t = (Cl*)amalloc(n * sizeof(Cl));
        if (!t) { fprintf(stderr, "TT allocation failed\\n"); exit(1); }
        for (size_t i = 0; i < n; ++i)
            ::new (static_cast<void*>(&t[i])) Cl;
        clear();
    }
    void clear() {
        for (size_t i = 0; i < n; ++i)
            for (E& entry : t[i].e) {
                entry.k.store(0, std::memory_order_relaxed);
                entry.d.store(0, std::memory_order_relaxed);
            }
        gen = 0;
    }
    Cl& at(U64 key) const { return t[(unsigned __int128)key * n >> 64]; }
    static Value to_tt(Value v, int ply) { return v >= MATE_IN_MAX ? v + ply : v <= -MATE_IN_MAX ? v - ply : v; }
    static Value from_tt(Value v, int ply) { return v >= MATE_IN_MAX ? v - ply : v <= -MATE_IN_MAX ? v + ply : v; }
    bool probe(Cl& c, U64 key, int ply, TTData& o) {   // caller passes the cluster (from at(key)) so probe+store on the
        for (int i = 0; i < 4; i++) {                   // same node's key don't each redo the 128-bit index multiply
            U64 d = c.e[i].d.load(std::memory_order_relaxed), k = c.e[i].k.load(std::memory_order_relaxed);
            if ((k ^ d) == key && d) {
                o.move = (Move)d; o.score = from_tt((int16_t)(d >> 16), ply); o.eval = (int16_t)(d >> 32); o.depth = (d >> 48) & 255;
                int gb = d >> 56; o.bound = gb & 3; o.pv = gb & 4;
                if ((unsigned)(gb >> 3) != (gen & 31)) { U64 nd = (d & 0x00FFFFFFFFFFFFFFULL) | ((U64)((gb & 7) | ((gen & 31) << 3)) << 56); c.e[i].d.store(nd, std::memory_order_relaxed); c.e[i].k.store(key ^ nd, std::memory_order_relaxed); }
                return true;
            }
        }
        return false;
    }
    void store(Cl& c, U64 key, Value v, Value ev, int depth, int bound, bool pv, Move m, int ply) {
        E* rep = nullptr; int repScore = 1 << 30; U64 old = 0; bool same = false;
        for (int i = 0; i < 4; i++) {
            U64 d = c.e[i].d.load(std::memory_order_relaxed), k = c.e[i].k.load(std::memory_order_relaxed);
            if (!d && !k) { rep = &c.e[i]; break; }
            if ((k ^ d) == key) { rep = &c.e[i]; same = true; old = d; break; }
            int age = ((int)(gen & 31) - (int)(d >> 59) + 32) & 31;
            const int depth = (int)((d >> 48) & 255);
            const int flags = (int)((d >> 56) & 7);
            // Keep deep, exact and PV entries longer; age still dominates stale data.
            const int s = depth - 8 * age
                + ((flags & B_EXACT) ? 4 : 0)
                + ((flags & 4) ? 2 : 0);
            if (s < repScore) { repScore = s; rep = &c.e[i]; }
        }
        if (same) {
            if (!m) m = (Move)old;
            // A qsearch or in-check store may not have a fresh static eval.
            // Preserve the existing eval instead of erasing a useful TT value.
            if (ev == NONE) ev = (int16_t)(old >> 32);
            int od = (old >> 48) & 255; unsigned og = (old >> 59);
            if (!(bound == B_EXACT || depth + 4 + 2 * pv > od || og != (gen & 31))) { if (m != (Move)old) { U64 nd = (old & ~0xFFFFULL) | m; rep->d.store(nd, std::memory_order_relaxed); rep->k.store(key ^ nd, std::memory_order_relaxed); } return; }
        }
        U64 d = (U64)m | ((U64)(uint16_t)to_tt(v, ply) << 16) | ((U64)(uint16_t)ev << 32) | ((U64)std::clamp(depth, 0, 255) << 48) |
            ((U64)(bound | (pv ? 4 : 0) | ((gen & 31) << 3)) << 56);
        if (!d) d = 1ULL << 63;
        rep->d.store(d, std::memory_order_relaxed);
        rep->k.store(key ^ d, std::memory_order_relaxed);
    }
    int hashfull() const {
        int c = 0; size_t lim = std::min<size_t>(n, 250);
        for (size_t i = 0; i < lim; i++) for (int j = 0; j < 4; j++) { U64 d = t[i].e[j].d.load(std::memory_order_relaxed); if (d && (unsigned)(d >> 59) == (gen & 31)) c++; }
        return c * 1000 / (int)(lim * 4);
    }
} TT;

// ----------------------------------------------------------------------------
//  Options / limits
// ----------------------------------------------------------------------------
struct Limits {
    i64 time[2] = { 0, 0 }, inc[2] = { 0, 0 }, movetime = 0; int movestogo = 0, depth = 0, mate = 0; U64 nodes = 0;
    bool infinite = false, ponder = false, timeGiven = false; std::vector<Move> searchmoves;
};
Limits LIM;
std::atomic<bool> Stop{ false }, Pondering{ false };
i64 StartTime, OptimumTime, MaximumTime;
bool UseTime = false;
int OptHash = 64, OptThreads = 1, OptMultiPV = 1, OptOverhead = 30, OptSyzProbeDepth = 1;
bool OptPonder = true;
bool OptAdaptiveTime = true;
double SearchComplexity = 0.5; // root-position estimate in [0, 1]
std::atomic<double> EvalInstability{ 0.0 };
Value PreviousRootEval = 0;
bool HasPreviousRootEval = false;
bool QuietSearchOutput = false; // suppress per-move UCI output during native SPSA self-play
bool OptUseMCTS = true;
bool OptAdaptiveMCTS = true;
int OptMCTSSimulations = 256;
int OptNullMinMaterial = 1300;   // null move is off when the mover has less non-pawn material than this (endgames)
int LMR[64][64];

// Search-tuning parameters. Defaults preserve the original search behavior.
int OptLMROffset = 80;            // hundredths: original 0.75
int OptLMRDivisor = 225;          // hundredths: original 2.25
int OptRazorMargin = 450;
int OptReverseFutilityMargin = 130;
int OptProbCutMargin = 190;
int OptFutilityBase = 140;

void init_lmr() {
    const double offset = OptLMROffset / 100.0;
    const double divisor = std::max(1, OptLMRDivisor) / 100.0;
    for (int d = 0; d < 64; d++) {
        for (int m = 0; m < 64; m++) {
            if (d == 0 || m == 0) LMR[d][m] = 0;
            else LMR[d][m] = std::max(0, (int)(offset + std::log((double)d) * std::log((double)m) / divisor));
        }
    }
}
std::string ExeDir;
std::string OptSyzPath = "<empty>", OptEvalFile = "nn-baff1ede1f90.nnue";   // back to the fast (SIMD, incremental) net by default; set EvalFile yourself to use the SF16.1 or v16 nets, with the speed trade-off noted in the README
std::atomic<U64> TBHits{ 0 };
int TBLargestPieces = 0;

// ----------------------------------------------------------------------------
//  Search
