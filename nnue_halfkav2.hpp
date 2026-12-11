// Stockfish 15 HalfKAv2 NNUE: HalfKAv2 -> 256 -> 32 -> 32 -> 1, 8 layer stacks.
// Compatible with standard Stockfish 15 nets (e.g., nn-46832cfbead3.nnue).
#pragma once

namespace NNUE_HalfKAv2 {

    constexpr int L1 = 256, PSQ_DIM = 41024, PSQT_B = 8, NSTACK = 8;
    constexpr int FC0 = 32;
    constexpr int L3 = 32;

    struct Stack {
        int32_t b0[FC0];
        int8_t w0[FC0 * (2 * L1)];
        int32_t b1[L3];
        int8_t w1[L3 * FC0];
        int32_t b2;
        int8_t w2[L3];
    };

    struct Net {
        std::vector<int16_t> bias;
        std::vector<int16_t> psqW;
        std::vector<int32_t> psqPsqt;
        std::vector<Stack> st;
    };
    Net net;
    bool loaded = false;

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
        if (ver != 0x7AF32F16u) return false; // Stockfish 15 file-format marker
        f.seekg(sz, std::ios::cur);
        uint32_t h;
        net.bias.assign(L1, 0);
        net.psqW.assign((size_t)PSQ_DIM * L1, 0);
        net.psqPsqt.assign((size_t)PSQ_DIM * PSQT_B, 0);
        if (!f.read((char*)&h, 4)) return false;
        if (!read_leb(f, net.bias.data(), L1, 2)) return false;
        if (!read_leb(f, net.psqW.data(), net.psqW.size(), 2)) return false;
        if (!read_leb(f, net.psqPsqt.data(), net.psqPsqt.size(), 4)) return false;
        net.st.resize(NSTACK);
        for (int s = 0; s < NSTACK; s++) {
            Stack& k = net.st[s];
            if (!f.read((char*)&h, 4)) return false;
            if (!f.read((char*)k.b0, sizeof k.b0) || !f.read((char*)k.w0, sizeof k.w0) || !f.read((char*)k.b1, sizeof k.b1) ||
                !f.read((char*)k.w1, sizeof k.w1) || !f.read((char*)&k.b2, 4) || !f.read((char*)k.w2, sizeof k.w2)) return false;
        }
        char extra;
        if (!f.read(&extra, 1)) { loaded = true; return true; }
        return false;
    }

    bool load_file(const std::string& p) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        return load(f);
    }

    int evaluate(const Position& p) {
        if (!loaded) return 0;
        alignas(32) int16_t acc[2][L1];
        int32_t psqt_acc[2][PSQT_B];
        for (int persp = 0; persp < 2; persp++) {
            memcpy(acc[persp], net.bias.data(), sizeof(int16_t) * L1);
            for (int b = 0; b < PSQT_B; b++) psqt_acc[persp][b] = 0;
            int ksq = lsb(p.pieces(persp, KING));
            int orient = OrientTBL[ksq] ^ (56 * persp);
            U64 o = p.occ();
            while (o) {
                int s = pop_lsb(o), pc = p.board[s], t = pc & 7, c = pc >> 3;
                int psi = (t - 1) * 64 + (c == persp ? 0 : 32);
                int idx = (s ^ orient) + psi + (ksq ^ (56 * persp)) * 641;
                if (idx >= 0 && idx < PSQ_DIM) {
                    const int16_t* w = &net.psqW[(size_t)idx * L1];
                    for (int j = 0; j < L1; j++) acc[persp][j] += w[j];
                    for (int b = 0; b < PSQT_B; b++) psqt_acc[persp][b] += net.psqPsqt[(size_t)idx * PSQT_B + b];
                }
            }
        }
        int stm = p.side;
        int bucket = (popcount(p.occ()) - 1) / 4;
        if (bucket >= NSTACK) bucket = NSTACK - 1;
        int psqt = (psqt_acc[stm][bucket] - psqt_acc[stm ^ 1][bucket]) / 2;

        alignas(32) uint8_t x[2 * L1];
        for (int q = 0; q < 2; q++) {
            const int16_t* a = acc[q == 0 ? stm : stm ^ 1];
            for (int j = 0; j < L1; j++) {
                x[q * L1 + j] = (uint8_t)std::clamp((int)a[j], 0, 127);
            }
        }
        const Stack& S = net.st[bucket];
        int32_t o0[FC0];
        for (int o = 0; o < FC0; o++) {
            int32_t s = S.b0[o];
            const int8_t* w = S.w0 + o * (2 * L1);
            for (int i = 0; i < 2 * L1; i++) s += (int)w[i] * x[i];
            o0[o] = s;
        }
        uint8_t cat[FC0];
        for (int o = 0; o < FC0; o++) {
            cat[o] = (uint8_t)std::clamp(o0[o] >> 6, 0, 127);
        }
        int32_t o1[L3];
        for (int o = 0; o < L3; o++) {
            int32_t s = S.b1[o];
            const int8_t* w = S.w1 + o * FC0;
            for (int i = 0; i < FC0; i++) s += (int)w[i] * cat[i];
            o1[o] = s;
        }
        uint8_t cr1[L3];
        for (int o = 0; o < L3; o++) cr1[o] = (uint8_t)std::clamp(o1[o] >> 6, 0, 127);
        int32_t s2 = S.b2;
        for (int i = 0; i < L3; i++) s2 += (int)S.w2[i] * cr1[i];
        int positional = s2;
        return (psqt + positional) / 16;
    }

} // namespace NNUE_HalfKAv2