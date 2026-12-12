// HalfKP NNUE loading, accumulator operations, and evaluation.
// Compiled into the single engine translation unit by ../amalgamate.py.
// ----------------------------------------------------------------------------
//  NNUE (HalfKP 41024 -> 256x2 -> 32 -> 32 -> 1), Stockfish 12 file format
// ----------------------------------------------------------------------------
namespace NNUE {
    constexpr int FT_IN = 41024, H = 256;
    std::vector<int16_t> ftW;
    int16_t ftB[H];
    int8_t w0[32 * 512], w1[32 * 32], w2[32];
    int32_t b0[32], b1[32], b2;
    bool loaded = false;

    bool load(std::istream& f) {
        auto rd = [&](void* p, size_t n) { f.read((char*)p, (std::streamsize)n); return (bool)f; };
        uint32_t ver, hash, sz;
        if (!rd(&ver, 4) || !rd(&hash, 4) || !rd(&sz, 4) || ver != 0x7AF32F16u) return false;
        f.seekg(sz, std::ios::cur);
        uint32_t h;
        ftW.assign((size_t)FT_IN * H, 0);
        bool ok = rd(&h, 4) && rd(ftB, H * 2) && rd(ftW.data(), (size_t)FT_IN * H * 2) && rd(&h, 4) &&
            rd(b0, 128) && rd(w0, sizeof w0) && rd(b1, 128) && rd(w1, sizeof w1) && rd(&b2, 4) && rd(w2, 32);
        loaded = ok;
        return ok;
    }
    bool load_file(const std::string& path) { std::ifstream f(path, std::ios::binary); return f && load(f); }

    inline int index(int persp, int ksq, int pc, int sq) {
        int o = persp == WHITE ? 0 : 63;
        return (sq ^ o) + (ptype(pc) - 1) * 128 + 1 + (pcolor(pc) == persp ? 0 : 64) + 641 * (ksq ^ o);
    }
    inline void add(int16_t* acc, int idx) {
        const int16_t* w = &ftW[(size_t)idx * H];
#if defined(__AVX2__)
        for (int j = 0; j < H; j += 16)
            _mm256_storeu_si256((__m256i*)(acc + j), _mm256_add_epi16(_mm256_loadu_si256((const __m256i*)(acc + j)), _mm256_loadu_si256((const __m256i*)(w + j))));
#else
        for (int j = 0; j < H; j++) acc[j] += w[j];
#endif
    }
    inline void sub(int16_t* acc, int idx) {
        const int16_t* w = &ftW[(size_t)idx * H];
#if defined(__AVX2__)
        for (int j = 0; j < H; j += 16)
            _mm256_storeu_si256((__m256i*)(acc + j), _mm256_sub_epi16(_mm256_loadu_si256((const __m256i*)(acc + j)), _mm256_loadu_si256((const __m256i*)(w + j))));
#else
        for (int j = 0; j < H; j++) acc[j] -= w[j];
#endif
    }

    inline void update(int16_t* acc, const int* rem, int nr,
        const int* add, int na) {
        const int16_t* subW[2] = { nullptr, nullptr };
        const int16_t* addW[2] = { nullptr, nullptr };
        for (int i = 0; i < nr; ++i)
            subW[i] = &ftW[(size_t)rem[i] * H];
        for (int i = 0; i < na; ++i)
            addW[i] = &ftW[(size_t)add[i] * H];

#if defined(__AVX2__)
        for (int j = 0; j < H; j += 16) {
            __m256i v = _mm256_loadu_si256((const __m256i*)(acc + j));
            for (int i = 0; i < nr; ++i)
                v = _mm256_sub_epi16(v, _mm256_loadu_si256((const __m256i*)(subW[i] + j)));
            for (int i = 0; i < na; ++i)
                v = _mm256_add_epi16(v, _mm256_loadu_si256((const __m256i*)(addW[i] + j)));
            _mm256_storeu_si256((__m256i*)(acc + j), v);
        }
#else
        for (int j = 0; j < H; ++j) {
            int v = acc[j];
            for (int i = 0; i < nr; ++i) v -= subW[i][j];
            for (int i = 0; i < na; ++i) v += addW[i][j];
            acc[j] = (int16_t)v;
        }
#endif
    }

    inline int evaluate(const int16_t acc[2][H], int stm) {
#if defined(__AVX2__)
        alignas(32) uint8_t x[512], y1[32], y2[32];
        const __m256i zero = _mm256_setzero_si256();
        const __m256i max8 = _mm256_set1_epi8(127);

        auto activate = [&](const int16_t* src, uint8_t* dst) {
            for (int i = 0; i < H; i += 32) {
                __m256i v0 = _mm256_loadu_si256((const __m256i*)(src + i));
                __m256i v1 = _mm256_loadu_si256((const __m256i*)(src + i + 16));
                __m256i packed = _mm256_packus_epi16(v0, v1);
                packed = _mm256_permute4x64_epi64(packed, 0xD8);
                _mm256_storeu_si256((__m256i*)(dst + i), _mm256_min_epu8(packed, max8));
            }
            };
        activate(acc[stm], x);
        activate(acc[stm ^ 1], x + H);

        const __m256i one16 = _mm256_set1_epi16(1);
        for (int o = 0; o < 32; o++) {
            // Four independent accumulators shorten the dependency chain in the
            // 512-input dot product while preserving the exact integer sum.
            __m256i sum0 = _mm256_setzero_si256();
            __m256i sum1 = _mm256_setzero_si256();
            __m256i sum2 = _mm256_setzero_si256();
            __m256i sum3 = _mm256_setzero_si256();
            const int8_t* w = w0 + o * 512;
            for (int i = 0; i < 512; i += 256) {
                const int j0 = i, j1 = i + 64, j2 = i + 128, j3 = i + 192;
                __m256i x00 = _mm256_loadu_si256((const __m256i*)(x + j0));
                __m256i w00 = _mm256_loadu_si256((const __m256i*)(w + j0));
                __m256i x01 = _mm256_loadu_si256((const __m256i*)(x + j0 + 32));
                __m256i w01 = _mm256_loadu_si256((const __m256i*)(w + j0 + 32));
                __m256i x10 = _mm256_loadu_si256((const __m256i*)(x + j1));
                __m256i w10 = _mm256_loadu_si256((const __m256i*)(w + j1));
                __m256i x11 = _mm256_loadu_si256((const __m256i*)(x + j1 + 32));
                __m256i w11 = _mm256_loadu_si256((const __m256i*)(w + j1 + 32));
                __m256i x20 = _mm256_loadu_si256((const __m256i*)(x + j2));
                __m256i w20 = _mm256_loadu_si256((const __m256i*)(w + j2));
                __m256i x21 = _mm256_loadu_si256((const __m256i*)(x + j2 + 32));
                __m256i w21 = _mm256_loadu_si256((const __m256i*)(w + j2 + 32));
                __m256i x30 = _mm256_loadu_si256((const __m256i*)(x + j3));
                __m256i w30 = _mm256_loadu_si256((const __m256i*)(w + j3));
                __m256i x31 = _mm256_loadu_si256((const __m256i*)(x + j3 + 32));
                __m256i w31 = _mm256_loadu_si256((const __m256i*)(w + j3 + 32));
                sum0 = _mm256_add_epi32(sum0, _mm256_madd_epi16(_mm256_maddubs_epi16(x00, w00), one16));
                sum0 = _mm256_add_epi32(sum0, _mm256_madd_epi16(_mm256_maddubs_epi16(x01, w01), one16));
                sum1 = _mm256_add_epi32(sum1, _mm256_madd_epi16(_mm256_maddubs_epi16(x10, w10), one16));
                sum1 = _mm256_add_epi32(sum1, _mm256_madd_epi16(_mm256_maddubs_epi16(x11, w11), one16));
                sum2 = _mm256_add_epi32(sum2, _mm256_madd_epi16(_mm256_maddubs_epi16(x20, w20), one16));
                sum2 = _mm256_add_epi32(sum2, _mm256_madd_epi16(_mm256_maddubs_epi16(x21, w21), one16));
                sum3 = _mm256_add_epi32(sum3, _mm256_madd_epi16(_mm256_maddubs_epi16(x30, w30), one16));
                sum3 = _mm256_add_epi32(sum3, _mm256_madd_epi16(_mm256_maddubs_epi16(x31, w31), one16));
            }
            __m256i sum32 = _mm256_add_epi32(_mm256_add_epi32(sum0, sum1), _mm256_add_epi32(sum2, sum3));
            __m128i sum128 = _mm_add_epi32(_mm256_castsi256_si128(sum32), _mm256_extracti128_si256(sum32, 1));
            sum128 = _mm_hadd_epi32(sum128, sum128);
            sum128 = _mm_hadd_epi32(sum128, sum128);
            int32_t s = b0[o] + _mm_cvtsi128_si32(sum128);
            y1[o] = (uint8_t)std::clamp(s >> 6, 0, 127);
        }

        for (int o = 0; o < 32; o++) {
            __m256i xv = _mm256_loadu_si256((const __m256i*)y1);
            __m256i wv = _mm256_loadu_si256((const __m256i*)(w1 + o * 32));
            __m256i sum32 = _mm256_madd_epi16(_mm256_maddubs_epi16(xv, wv), one16);
            __m128i sum128 = _mm_add_epi32(_mm256_castsi256_si128(sum32), _mm256_extracti128_si256(sum32, 1));
            sum128 = _mm_hadd_epi32(sum128, sum128);
            sum128 = _mm_hadd_epi32(sum128, sum128);
            int32_t s = b1[o] + _mm_cvtsi128_si32(sum128);
            y2[o] = (uint8_t)std::clamp(s >> 6, 0, 127);
        }
        int32_t s = b2;
        for (int i = 0; i < 32; i++) s += (int)w2[i] * y2[i];
        return s / 16;
#else
        alignas(32) uint8_t x[512], y1[32], y2[32];
        for (int i = 0; i < H; i++) {
            x[i] = (uint8_t)std::clamp((int)acc[stm][i], 0, 127);
            x[H + i] = (uint8_t)std::clamp((int)acc[stm ^ 1][i], 0, 127);
        }
        for (int o = 0; o < 32; o++) {
            int32_t s = b0[o]; const int8_t* w = w0 + o * 512;
            for (int i = 0; i < 512; i++) s += (int)w[i] * x[i];
            y1[o] = (uint8_t)std::clamp(s >> 6, 0, 127);
        }
        for (int o = 0; o < 32; o++) {
            int32_t s = b1[o]; const int8_t* w = w1 + o * 32;
            for (int i = 0; i < 32; i++) s += (int)w[i] * y1[i];
            y2[o] = (uint8_t)std::clamp(s >> 6, 0, 127);
        }
        int32_t s = b2;
        for (int i = 0; i < 32; i++) s += (int)w2[i] * y2[i];
        return s / 16;
#endif
    }
}  // namespace NNUE
std::atomic<int> correctionHistory[2][16384] = {};
// ----------------------------------------------------------------------------
