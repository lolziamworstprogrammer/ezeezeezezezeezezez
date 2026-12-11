// Stockfish 16.1 nets (SFNNv8-era): HalfKAv2_hm only (no threats, no pawn-pairs) -> L1 -> 15(+1 skip) -> 32 -> 1,
// 8 layer stacks. Templated on L1 so the "big" and "small" nets (which share every dimension except the feature-
// transformer width) are one implementation, not two near-duplicate copies -- a prior session's copy-pasted duplicate
// of similar code elsewhere in the engine caused a real compile-breaking bug, which is the reason this is a template
// instead. Both instantiations below are confirmed byte-exact against the real files (parses to the exact last byte,
// sections located directly in the raw data, not assumed):
//   HalfKANet<2560> matches nn-b1a57edbea57.nnue (SF 16.1 EvalFileDefaultNameBig,   hash 0x1c103072)
//   HalfKANet<128>  matches nn-baff1ede1f90.nnue (SF 16.1 EvalFileDefaultNameSmall, hash 0x1c103c92)
#pragma once

template <int L1>
struct HalfKANet {
    static constexpr int PSQ_DIM = 22528, PSQT_B = 8, NSTACK = 8;
    static constexpr int FC0 = 15, FC0_PHYS = FC0 + 1;
    static constexpr int L3 = 32, W1_IN = 32;

    struct Stack {
        int32_t b0[FC0_PHYS]; int8_t w0[FC0_PHYS * L1];
        int32_t b1[L3];       int8_t w1[L3 * W1_IN];
        int32_t b2;           int8_t w2[L3];
    };

    std::vector<int16_t> bias, psqW;
    std::vector<int32_t> psqPsqt;
    std::vector<Stack> st;
    bool loaded = false;
    bool TransposeW0 = false;   // confirmed correct for both these nets
    uint32_t expectHash;        // distinguishes big vs small when both share the same file-format version

    explicit HalfKANet(uint32_t hash) : expectHash(hash) {}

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
            if (shift < 64 && (b & 0x40)) v |= -((int64_t)1 << shift);
            if (bytesPerValue == 2) ((int16_t*)dst)[i] = (int16_t)v; else ((int32_t*)dst)[i] = (int32_t)v;
        }
        return pos == n;
    }

    bool load(std::istream& f) {
        loaded = false;
        uint32_t ver, hash, sz;
        if (!f.read((char*)&ver, 4) || !f.read((char*)&hash, 4) || !f.read((char*)&sz, 4)) return false;
        if (ver != 0x7AF32F20u || hash != expectHash) return false;   // the hash check is what tells big and small apart
        f.seekg(sz, std::ios::cur);
        uint32_t h;
        bias.assign(L1, 0); psqW.assign((size_t)PSQ_DIM * L1, 0); psqPsqt.assign((size_t)PSQ_DIM * PSQT_B, 0);
        if (!f.read((char*)&h, 4)) return false;
        if (!read_leb(f, bias.data(), L1, 2)) return false;
        if (!read_leb(f, psqW.data(), psqW.size(), 2)) return false;
        if (!read_leb(f, psqPsqt.data(), psqPsqt.size(), 4)) return false;
        st.resize(NSTACK);
        for (int s = 0; s < NSTACK; s++) {
            Stack& k = st[s];
            if (!f.read((char*)&h, 4)) return false;
            if (!f.read((char*)k.b0, sizeof k.b0) || !f.read((char*)k.w0, sizeof k.w0) || !f.read((char*)k.b1, sizeof k.b1) ||
                !f.read((char*)k.w1, sizeof k.w1) || !f.read((char*)&k.b2, 4) || !f.read((char*)k.w2, sizeof k.w2)) return false;
        }
        char extra;
        if (!f.read(&extra, 1)) { loaded = true; return true; }
        return false;
    }
    bool load_file(const std::string& p) { std::ifstream f(p, std::ios::binary); if (!f) return false; return load(f); }

    struct Debug { int32_t fc0[FC0_PHYS], fc1[L3], fc2, skip, psqt, positional; };

    int evaluate(const Position& p, Debug* dbg = nullptr) {
        alignas(32) int16_t acc[2][L1];
        int32_t psqt_acc[2][PSQT_B];
        for (int persp = 0; persp < 2; persp++) {
            memcpy(acc[persp], bias.data(), sizeof(int16_t) * L1);
            for (int b = 0; b < PSQT_B; b++) psqt_acc[persp][b] = 0;
            int ksq = lsb(p.pieces(persp, KING));
            int orient = NNUE16::OrientTBL[ksq] ^ (56 * persp);
            U64 o = p.occ();
            while (o) {
                int s = pop_lsb(o), pc = p.board[s], t = pc & 7, c = pc >> 3;
                int psi = t == KING ? 640 : (t - 1) * 128 + (c == persp ? 0 : 64);
                int idx = (s ^ orient) + psi + NNUE16::KingBucket[ksq ^ (56 * persp)];
                const int16_t* w = &psqW[(size_t)idx * L1];
                for (int j = 0; j < L1; j++) acc[persp][j] += w[j];
                for (int b = 0; b < PSQT_B; b++) psqt_acc[persp][b] += psqPsqt[(size_t)idx * PSQT_B + b];
            }
        }
        int stm = p.side;
        int bucket = (popcount(p.occ()) - 1) / 4;
        int psqt = (psqt_acc[stm][bucket] - psqt_acc[stm ^ 1][bucket]) / 2;

        alignas(32) uint8_t x[L1];
        for (int q = 0; q < 2; q++) {
            const int16_t* a = acc[q == 0 ? stm : stm ^ 1];
            for (int j = 0; j < L1 / 2; j++) {
                int v0 = std::clamp((int)a[j], 0, 127), v1 = std::clamp((int)a[j + L1 / 2], 0, 127);
                x[q * (L1 / 2) + j] = (uint8_t)((v0 * v1) >> 7);
            }
        }
        const Stack& S = st[bucket];
        int32_t o0[FC0_PHYS];
        if (TransposeW0) {
            for (int o = 0; o < FC0_PHYS; o++) o0[o] = S.b0[o];
            for (int i = 0; i < L1; i++) { const int8_t* w = S.w0 + i * FC0_PHYS; for (int o = 0; o < FC0_PHYS; o++) o0[o] += (int)w[o] * x[i]; }
        }
        else {
            for (int o = 0; o < FC0_PHYS; o++) { int32_t s = S.b0[o]; const int8_t* w = S.w0 + o * L1; for (int i = 0; i < L1; i++) s += (int)w[i] * x[i]; o0[o] = s; }
        }
        uint8_t cat[W1_IN] = { 0 };
        for (int o = 0; o < FC0; o++) {
            cat[o] = (uint8_t)std::min<long long>(127, ((long long)o0[o] * o0[o]) >> (2 * 7 + 7));
            cat[FC0 + o] = (uint8_t)std::clamp(o0[o] >> 7, 0, 127);
        }
        int32_t o1[L3];
        for (int o = 0; o < L3; o++) { int32_t s = S.b1[o]; const int8_t* w = S.w1 + o * W1_IN; for (int i = 0; i < W1_IN; i++) s += (int)w[i] * cat[i]; o1[o] = s; }
        uint8_t cr1[L3];
        for (int o = 0; o < L3; o++) cr1[o] = (uint8_t)std::clamp(o1[o] >> 6, 0, 127);
        int32_t s2 = S.b2;
        for (int i = 0; i < L3; i++) s2 += (int)S.w2[i] * cr1[i];
        int32_t skip = (int32_t)(((int64_t)o0[FC0] * (600 * 16)) / (127 * (1 << 6)));
        int32_t positional = s2 + skip;
        if (dbg) { memcpy(dbg->fc0, o0, sizeof o0); memcpy(dbg->fc1, o1, sizeof o1); dbg->fc2 = s2; dbg->skip = skip; dbg->psqt = psqt; dbg->positional = positional; }
        return (psqt + positional) / 16;
    }
};

HalfKANet<2560> NNUE_SF161Big(0x1c103072u);
HalfKANet<128> NNUE_SF161Small(0x1c103c92u);