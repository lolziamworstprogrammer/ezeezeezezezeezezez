// Shared primitive types, bitboards, attack tables, and Zobrist data.
// Compiled into the single engine translation unit by ../amalgamate.py.
typedef uint64_t U64;
typedef uint16_t Move;
typedef int Value;
typedef int64_t i64;

enum Color { WHITE, BLACK };
enum PT { NO_PT, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };
enum MT { NORMAL, PROMO, EP, CASTLE };
enum Bound { B_NONE, B_UPPER, B_LOWER, B_EXACT };

constexpr int MAX_PLY = 246;
constexpr Value MATE = 32000, MATE_IN_MAX = MATE - MAX_PLY;
constexpr Value TBWIN = MATE_IN_MAX - MAX_PLY - 1, TBWIN_IN_MAX = TBWIN - MAX_PLY;
constexpr Value INF = 32001, NONE = 32002;
constexpr Move NULLMV = 65535;
constexpr int PieceValue[7] = { 0, 208, 781, 825, 1276, 2538, 0 };
constexpr int PAWN_CP = 208;

inline int popcount(U64 b) { return __builtin_popcountll(b); }
inline int lsb(U64 b) { return __builtin_ctzll(b); }
inline int pop_lsb(U64& b) { int s = lsb(b); b &= b - 1; return s; }
inline U64 bb(int s) { return 1ULL << s; }
inline int make_piece(int c, int pt) { return pt + 8 * c; }
inline int ptype(int p) { return p & 7; }
inline int pcolor(int p) { return p >> 3; }

inline Move mk(int f, int t, int ty = 0, int pr = 0) { return (Move)(f | (t << 6) | (ty << 12) | (pr << 14)); }
inline int mfrom(Move m) { return m & 63; }
inline int mto(Move m) { return (m >> 6) & 63; }
inline int mtype(Move m) { return (m >> 12) & 3; }
inline int mpromo(Move m) { return KNIGHT + (m >> 14); }

#if defined(__GNUC__) || defined(__clang__)
#define PREFETCH(addr) __builtin_prefetch(addr)
#else
#define PREFETCH(addr) ((void)0)
#endif

inline i64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ----------------------------------------------------------------------------
//  Attack tables / magic bitboards
// ----------------------------------------------------------------------------
U64 PawnAtt[2][64], KnightAtt[64], KingAtt[64];
struct Magic { U64 mask, magic; U64* att; int shift; };
Magic RMagic[64], BMagic[64];
U64 RTab[0x19000], BTab[0x1480];

inline U64 rook_att(int s, U64 occ) { const Magic& m = RMagic[s]; return m.att[((occ & m.mask) * m.magic) >> m.shift]; }
inline U64 bishop_att(int s, U64 occ) { const Magic& m = BMagic[s]; return m.att[((occ & m.mask) * m.magic) >> m.shift]; }

static U64 slide(int s, U64 occ, bool rook) {
    static const int rd[4][2] = { { 1, 0 },{ -1, 0 },{ 0, 1 },{ 0, -1 } }, bd[4][2] = { { 1, 1 },{ 1, -1 },{ -1, 1 },{ -1, -1 } };
    U64 r = 0;
    for (int d = 0; d < 4; d++) {
        int dr = rook ? rd[d][0] : bd[d][0], df = rook ? rd[d][1] : bd[d][1];
        int rr = (s >> 3) + dr, ff = (s & 7) + df;
        while (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) {
            U64 b = bb(rr * 8 + ff); r |= b;
            if (occ & b) break;
            rr += dr; ff += df;
        }
    }
    return r;
}
struct Rng {
    U64 s;
    U64 next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 2685821657736338717ULL; }
    U64 sparse() { return next() & next() & next(); }
};
static void init_magics(bool rook, Magic* mg, U64* table) {
    static const int seeds[8] = { 728, 10316, 55013, 32803, 12281, 15100, 16645, 255 };
    std::vector<U64> occ(4096), ref(4096);
    std::vector<int> epoch(4096, 0);
    int cnt = 0, size = 0;
    for (int s = 0; s < 64; s++) {
        Magic& m = mg[s];
        U64 fa = 0x0101010101010101ULL;
        U64 edges = ((0xFFULL | (0xFFULL << 56)) & ~(0xFFULL << (8 * (s >> 3)))) | ((fa | (fa << 7)) & ~(fa << (s & 7)));
        m.mask = slide(s, 0, rook) & ~edges;
        m.shift = 64 - popcount(m.mask);
        m.att = s == 0 ? table : mg[s - 1].att + size;
        U64 b = 0; size = 0;
        do { occ[size] = b; ref[size] = slide(s, b, rook); size++; b = (b - m.mask) & m.mask; } while (b);
        Rng rng{ (U64)seeds[s >> 3] };
        for (int i = 0; i < size;) {
            for (m.magic = 0; popcount((m.magic * m.mask) >> 56) < 6;) m.magic = rng.sparse();
            for (++cnt, i = 0; i < size; i++) {
                unsigned idx = ((occ[i] & m.mask) * m.magic) >> m.shift;
                if (epoch[idx] < cnt) { epoch[idx] = cnt; m.att[idx] = ref[i]; }
                else if (m.att[idx] != ref[i]) break;
            }
        }
    }
}

U64 Between[64][64], Line[64][64];
enum { GEN_ALL, GEN_CAPS, GEN_QUIETS };
inline U64 rank_bb(int r) { return 0xFFULL << (8 * r); }
U64 ZPsq[16][64], ZCast[16], ZEp[8], ZSide;
int CastleMask[64];

static void init_tables() {
    for (int s = 0; s < 64; s++) {
        int r = s >> 3, f = s & 7;
        for (int dr = -1; dr <= 1; dr++)
            for (int df = -1; df <= 1; df++) {
                if (!dr && !df) continue;
                int rr = r + dr, ff = f + df;
                if (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) KingAtt[s] |= bb(rr * 8 + ff);
            }
        static const int kn[8][2] = { { 1, 2 },{ 2, 1 },{ -1, 2 },{ -2, 1 },{ 1, -2 },{ 2, -1 },{ -1, -2 },{ -2, -1 } };
        for (auto& d : kn) { int rr = r + d[0], ff = f + d[1]; if (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) KnightAtt[s] |= bb(rr * 8 + ff); }
        for (int df = -1; df <= 1; df += 2) {
            if (f + df >= 0 && f + df < 8) {
                if (r < 7) PawnAtt[WHITE][s] |= bb((r + 1) * 8 + f + df);
                if (r > 0) PawnAtt[BLACK][s] |= bb((r - 1) * 8 + f + df);
            }
        }
    }
    init_magics(true, RMagic, RTab);
    init_magics(false, BMagic, BTab);
    for (int a = 0; a < 64; a++)
        for (int b = 0; b < 64; b++) {
            if (a == b) continue;
            if (rook_att(a, 0) & bb(b)) { Line[a][b] = (rook_att(a, 0) & rook_att(b, 0)) | bb(a) | bb(b); Between[a][b] = rook_att(a, bb(b)) & rook_att(b, bb(a)); }
            else if (bishop_att(a, 0) & bb(b)) { Line[a][b] = (bishop_att(a, 0) & bishop_att(b, 0)) | bb(a) | bb(b); Between[a][b] = bishop_att(a, bb(b)) & bishop_att(b, bb(a)); }
        }
    Rng z{ 0x9E3779B97F4A7C15ULL };
    for (auto& a : ZPsq) for (auto& b : a) b = z.next();
    for (auto& a : ZCast) a = z.next();
    for (auto& a : ZEp) a = z.next();
    ZSide = z.next();
    for (int i = 0; i < 64; i++) CastleMask[i] = 15;
    CastleMask[4] &= ~3; CastleMask[0] &= ~2; CastleMask[7] &= ~1;
    CastleMask[60] &= ~12; CastleMask[56] &= ~8; CastleMask[63] &= ~4;
}

