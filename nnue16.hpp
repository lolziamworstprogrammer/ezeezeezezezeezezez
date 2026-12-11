// SFNNv16-style NNUE (Stockfish dev-20260720+): HalfKAv2_hm + FullThreats + PP_3Wide -> 1024 -> 32 -> 32 -> 1, 8 layer stacks.
// Evaluator computes the feature-transformer accumulators from scratch (no incremental update yet).
// Piece codes / squares are identical to the engine's (white 1..6, black 9..14; a1 = 0).
#pragma once

namespace NNUE16 {

constexpr int L1 = 1024, PSQ_DIM = 22528, THR_DIM = 59808, PP_DIM = 4560, PSQT_B = 8, NSTACK = 8;

struct Stack {
    int32_t b0[32]; int8_t w0[32 * L1];
    int32_t b1[32]; int8_t w1[32 * 64];
    int32_t b2;     int8_t w2[128];
};

struct Net {
    std::vector<int16_t> bias, psqW;
    std::vector<int8_t> thrW, ppW;
    std::vector<int32_t> thrPsqt, ppPsqt, psqPsqt;
    std::vector<Stack> st;
};
Net net;
bool loaded = false;
// tuning knobs (kept as variables so the layout/scaling hypotheses can be tested without recompiling)
bool TransposeW0 = true;
int FT_SCALE_SHIFT = 7;          // pairwise product: (a*b) >> 7 with a,b in 0..127
int L0_SHIFT = 7;                // first-layer activation shift (WeightScaleBits + 1)
int FINAL_DEN_MUL = 2;           // the "*2" in the output denominator
int HIDDEN_ONE = 127;

// ---------------------------------------------------------------- file parsing
static bool read_leb(std::istream& f, void* dst, size_t count, int bytesPerValue) {
    char magic[17];
    if (!f.read(magic, 17) || memcmp(magic, "COMPRESSED_LEB128", 17) != 0) return false;
    uint32_t n; if (!f.read((char*)&n, 4)) return false;
    std::vector<uint8_t> buf(n);
    if (!f.read((char*)buf.data(), n)) return false;
    size_t pos = 0;
    for (size_t i = 0; i < count; i++) {
        int64_t v = 0; int shift = 0; uint8_t b;
        do {
            if (pos >= n) return false;
            b = buf[pos++]; v |= (int64_t)(b & 0x7f) << shift; shift += 7;
        } while (b & 0x80);
        if (shift < 64 && (b & 0x40)) v |= -((int64_t)1 << shift);   // sign extend
        if (bytesPerValue == 2) ((int16_t*)dst)[i] = (int16_t)v; else ((int32_t*)dst)[i] = (int32_t)v;
    }
    return pos == n;
}

bool load(std::istream& f) {
    uint32_t ver, hash, sz;
    loaded = false;
    if (!f.read((char*)&ver, 4) || !f.read((char*)&hash, 4) || !f.read((char*)&sz, 4)) return false;
    if (ver != 0x6A448AFAu) return false;   // generic modern NNUE file-format marker; architecture itself is identified by `hash`, not checked here
    f.seekg(sz, std::ios::cur);
    uint32_t h;
    net.bias.assign(L1, 0); net.thrW.assign((size_t)THR_DIM * L1, 0); net.ppW.assign((size_t)PP_DIM * L1, 0); net.psqW.assign((size_t)PSQ_DIM * L1, 0);
    net.thrPsqt.assign((size_t)THR_DIM * PSQT_B, 0); net.ppPsqt.assign((size_t)PP_DIM * PSQT_B, 0); net.psqPsqt.assign((size_t)PSQ_DIM * PSQT_B, 0);
    if (!f.read((char*)&h, 4)) return false;
    if (!read_leb(f, net.bias.data(), L1, 2)) return false;
    if (!f.read((char*)net.thrW.data(), net.thrW.size())) return false;
    if (!read_leb(f, net.thrPsqt.data(), net.thrPsqt.size(), 4)) return false;
    if (!f.read((char*)net.ppW.data(), net.ppW.size())) return false;
    if (!read_leb(f, net.ppPsqt.data(), net.ppPsqt.size(), 4)) return false;
    if (!read_leb(f, net.psqW.data(), net.psqW.size(), 2)) return false;
    if (!read_leb(f, net.psqPsqt.data(), net.psqPsqt.size(), 4)) return false;
    net.st.resize(NSTACK);
    for (int s = 0; s < NSTACK; s++) {
        Stack& k = net.st[s];
        if (!f.read((char*)&h, 4)) return false;
        if (!f.read((char*)k.b0, sizeof k.b0) || !f.read((char*)k.w0, sizeof k.w0) || !f.read((char*)k.b1, sizeof k.b1) ||
            !f.read((char*)k.w1, sizeof k.w1) || !f.read((char*)&k.b2, 4) || !f.read((char*)k.w2, sizeof k.w2)) return false;
    }
    // This architecture's feature/layer sizes are hardcoded for one specific net (SFNNv16, hash matching nn-89cb98a217f7.nnue).
    // A different architecture sharing the same file-format version marker would misparse; require the stream to land
    // exactly at EOF as a (partial, but cheap) check that the sizes we assumed actually matched this file.
    char extra;
    bool atEof = !f.read(&extra, 1);
    if (!atEof) return false;
    loaded = true;
    return true;
}
bool load_file(const std::string& p) { std::ifstream f(p, std::ios::binary); if (!f) return false; return load(f); }

// ---------------------------------------------------------------- feature index tables
struct HO { int cumPiece = 0, cum = 0; };
HO helperOff[16];
int offs[16][64];
uint32_t lut1[16][16][2];
uint8_t lut2[16][64][64];
int8_t OrientTBL[64];
int KingBucket[64];
constexpr int numValidTargets[16] = {0, 4, 10, 8, 8, 10, 0, 0, 0, 4, 10, 8, 8, 10, 0, 0};
constexpr int tmap[6][6] = {{-1, 0, -1, 1, -1, -1}, {0, 1, 2, 3, 4, -1}, {0, 1, 2, 3, -1, -1}, {0, 1, 2, 3, -1, -1}, {0, 1, 2, 3, 4, -1}, {-1, -1, -1, -1, -1, -1}};

static U64 emptyAttacks(int piece, int sq) {
    int t = piece & 7, c = piece >> 3;
    switch (t) {
        case PAWN: return PawnAtt[c][sq];
        case KNIGHT: return KnightAtt[sq];
        case BISHOP: return bishop_att(sq, 0);
        case ROOK: return rook_att(sq, 0);
        case QUEEN: return bishop_att(sq, 0) | rook_att(sq, 0);
        default: return KingAtt[sq];
    }
}

void init_tables() {
    static const int order[12] = {1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 13, 14};
    int cum = 0;
    for (int p : order) {
        int cp = 0;
        for (int from = 0; from < 64; from++) {
            offs[p][from] = cp;
            if ((p & 7) != PAWN) cp += popcount(emptyAttacks(p, from));
            else if (from >= 8 && from <= 55) cp += popcount(PawnAtt[p >> 3][from]);
        }
        helperOff[p] = {cp, cum};
        cum += numValidTargets[p] * cp;
    }
    const uint32_t DIMS = THR_DIM;
    if (cum != (int)DIMS) { fprintf(stderr, "NNUE16: threat dimension mismatch %d != %u\n", cum, DIMS); }
    for (int a : order) for (int d : order) {
        bool enemy = (a ^ d) == 8;
        int at = a & 7, dt = d & 7;
        int map = tmap[at - 1][dt - 1];
        bool semi = at == dt && (enemy || at != PAWN);
        uint32_t feature = helperOff[a].cum + ((d >> 3) * (numValidTargets[a] / 2) + map) * helperOff[a].cumPiece;
        bool excluded = map < 0;
        lut1[a][d][0] = excluded ? DIMS : feature;
        lut1[a][d][1] = (excluded || semi) ? DIMS : feature;
    }
    for (int p : order) for (int from = 0; from < 64; from++) {
        U64 att = emptyAttacks(p, from);
        for (int to = 0; to < 64; to++) lut2[p][from][to] = (uint8_t)popcount(((1ULL << to) - 1) & att);
    }
    for (int s = 0; s < 64; s++) OrientTBL[s] = (s & 7) < 4 ? 7 : 0;   // file a-d -> SQ_H1(7), file e-h -> SQ_A1(0)
    static const int kb[8][4] = {{28, 29, 30, 31}, {24, 25, 26, 27}, {20, 21, 22, 23}, {16, 17, 18, 19}, {12, 13, 14, 15}, {8, 9, 10, 11}, {4, 5, 6, 7}, {0, 1, 2, 3}};
    for (int s = 0; s < 64; s++) { int r = s >> 3, f = s & 7; KingBucket[s] = kb[r][f < 4 ? f : 7 - f] * 704; }
}

// ---------------------------------------------------------------- evaluation
struct Acc { int16_t a[2][L1]; int32_t psqt[2][PSQT_B]; };

inline void add_row(int16_t* acc, const int16_t* w) { for (int j = 0; j < L1; j++) acc[j] += w[j]; }
inline void add_row8(int16_t* acc, const int8_t* w) { for (int j = 0; j < L1; j++) acc[j] += w[j]; }

bool EnableThreats=true, EnablePairs=true;
void build_acc(const Position& p, Acc& A) {
    for (int persp = 0; persp < 2; persp++) {
        int16_t* acc = A.a[persp]; int32_t* ps = A.psqt[persp];
        memcpy(acc, net.bias.data(), sizeof(int16_t) * L1);
        for (int b = 0; b < PSQT_B; b++) ps[b] = 0;
        int ksq = lsb(p.pieces(persp, KING));
        int orient = OrientTBL[ksq] ^ (56 * persp);
        // --- PSQ (HalfKAv2_hm)
        U64 occ = p.occ(), o = occ;
        while (o) {
            int s = pop_lsb(o), pc = p.board[s], t = pc & 7, c = pc >> 3;
            int psi = t == KING ? 640 : (t - 1) * 128 + (c == persp ? 0 : 64);
            int idx = (s ^ orient) + psi + KingBucket[ksq ^ (56 * persp)];
            add_row(acc, &net.psqW[(size_t)idx * L1]);
            for (int b = 0; b < PSQT_B; b++) ps[b] += net.psqPsqt[(size_t)idx * PSQT_B + b];
        }
        // --- threats
        U64 own;
        if(EnableThreats){
        for (int pc = 1; pc <= 14; pc++) {
            if ((pc & 7) == 0 || (pc & 7) == 7 || (pc & 7) == KING) continue;
            int t = pc & 7, c = pc >> 3;
            U64 bbp = p.byType[t] & p.byColor[c];
            while (bbp) {
                int from = pop_lsb(bbp);
                U64 att = t == PAWN ? PawnAtt[c][from] : t == KNIGHT ? KnightAtt[from] : t == BISHOP ? bishop_att(from, occ) : t == ROOK ? rook_att(from, occ) : (bishop_att(from, occ) | rook_att(from, occ));
                att &= occ;
                while (att) {
                    int to = pop_lsb(att);
                    int attacked = p.board[to];
                    int fo = from ^ orient, to_o = to ^ orient;
                    int ao = pc ^ (8 * persp), do_ = attacked ^ (8 * persp);
                    uint32_t idx = lut1[ao][do_][fo < to_o] + offs[ao][fo] + lut2[ao][fo][to_o];
                    if (idx < (uint32_t)THR_DIM) {
                        add_row8(acc, &net.thrW[(size_t)idx * L1]);
                        for (int b = 0; b < PSQT_B; b++) ps[b] += net.thrPsqt[(size_t)idx * PSQT_B + b];
                    }
                }
            }
        }
        } (void)own;
        // --- pawn pairs (same or adjacent files)
        if(EnablePairs){
        int ids[16], fl[16], n = 0;
        for (int c = 0; c < 2; c++) {
            U64 b = p.byType[PAWN] & p.byColor[c];
            while (b) { int s = pop_lsb(b); int so = s ^ orient; ids[n] = 48 * (c ^ persp) + so - 8; fl[n] = so & 7; n++; }
        }
        for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) {
            if (std::abs(fl[i] - fl[j]) > 1) continue;
            int hi = std::max(ids[i], ids[j]), lo = std::min(ids[i], ids[j]);
            int idx = hi * (hi - 1) / 2 + lo;
            add_row8(acc, &net.ppW[(size_t)idx * L1]);
            for (int b = 0; b < PSQT_B; b++) ps[b] += net.ppPsqt[(size_t)idx * PSQT_B + b];
        }
        }
    }
}

struct Debug { int fc0[32], sqr0[32], cr0[32], fc1[32], fc2; int psqt, positional, skip; };

// returns evaluation in the engine's internal units (side to move), roughly 1 pawn ~ 208
int evaluate(const Position& p, Debug* dbg = nullptr) {
    Acc A; build_acc(p, A);
    int stm = p.side;
    int bucket = (popcount(p.occ()) - 1) / 4;
    int psqt = (A.psqt[stm][bucket] - A.psqt[stm ^ 1][bucket]) / 2;
    alignas(32) uint8_t x[L1];
    for (int q = 0; q < 2; q++) {
        const int16_t* acc = A.a[q == 0 ? stm : stm ^ 1];
        for (int j = 0; j < L1 / 2; j++) {
            int a = std::clamp((int)acc[j], 0, 127), b = std::clamp((int)acc[j + L1 / 2], 0, 127);
            x[q * (L1 / 2) + j] = (uint8_t)((a * b) >> FT_SCALE_SHIFT);
        }
    }
    const Stack& S = net.st[bucket];
    int32_t o0[32];
    if (!TransposeW0) { for (int o = 0; o < 32; o++) { int32_t s = S.b0[o]; const int8_t* w = S.w0 + o * L1; for (int i = 0; i < L1; i++) s += (int)w[i] * x[i]; o0[o] = s; } }
    else { for (int o = 0; o < 32; o++) o0[o] = S.b0[o]; for (int i = 0; i < L1; i++) { const int8_t* w = S.w0 + i * 32; for (int o = 0; o < 32; o++) o0[o] += (int)w[o] * x[i]; } }
    uint8_t cat[128];
    for (int o = 0; o < 32; o++) {
        cat[o] = (uint8_t)std::min<long long>(127, ((long long)o0[o] * o0[o]) >> (2 * L0_SHIFT + 7));
        cat[32 + o] = (uint8_t)std::clamp(o0[o] >> L0_SHIFT, 0, 127);
    }
    int32_t o1[32];
    for (int o = 0; o < 32; o++) { int32_t s = S.b1[o]; for (int i = 0; i < 64; i++) s += (int)S.w1[o * 64 + i] * cat[i]; o1[o] = s; }
    for (int o = 0; o < 32; o++) {
        cat[64 + o] = (uint8_t)std::min<long long>(127, ((long long)o1[o] * o1[o]) >> (2 * 6 + 7));
        cat[96 + o] = (uint8_t)std::clamp(o1[o] >> 6, 0, 127);
    }
    int32_t s2 = S.b2;
    for (int i = 0; i < 128; i++) s2 += (int)S.w2[i] * cat[i];
    int32_t skip = o0[30] - o0[31];
    long long fwd = (long long)s2 + skip;
    int positional = (int)((fwd * (600LL * 16)) / ((long long)HIDDEN_ONE * 64 * FINAL_DEN_MUL));
    if (dbg) { for (int i = 0; i < 32; i++) { dbg->fc0[i] = o0[i]; dbg->sqr0[i] = cat[i]; dbg->cr0[i] = cat[32 + i]; dbg->fc1[i] = o1[i]; } dbg->fc2 = s2; dbg->psqt = psqt; dbg->positional = positional; dbg->skip = skip; }
    return (psqt + positional) / 16;      // Stockfish internal units are 1/16 of this scale before its own normalisation
}

}  // namespace NNUE16
