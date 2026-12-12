// Tuning, NNUE selection/loading, UCI commands, and benchmark helpers.
// Embedded into the standalone engine by src/amalgamate.py.
struct TuneParams { int v[7]; };
static const int TuneMin[7] = { 0, 100, 100, 50, 50, 50, 0 };
static const int TuneMax[7] = { 200, 500, 1000, 300, 400, 300, 8000 };
static const int TuneC[7] = { 5, 10, 30, 10, 10, 10, 100 };
static const double TuneA[7] = { 12.0, 20.0, 40.0, 15.0, 15.0, 15.0, 150.0 };
static const char* TuneNames[7] = {
    "LMROffset", "LMRDivisor", "RazorMargin", "ReverseFutilityMargin",
    "ProbCutMargin", "FutilityBase", "NullMoveMinMaterial"
};

TuneParams get_tune_params() {
    return { { OptLMROffset, OptLMRDivisor, OptRazorMargin,
              OptReverseFutilityMargin, OptProbCutMargin, OptFutilityBase,
              OptNullMinMaterial } };
}
void set_tune_params(const TuneParams& p) {
    OptLMROffset = std::clamp(p.v[0], TuneMin[0], TuneMax[0]);
    OptLMRDivisor = std::clamp(p.v[1], TuneMin[1], TuneMax[1]);
    OptRazorMargin = std::clamp(p.v[2], TuneMin[2], TuneMax[2]);
    OptReverseFutilityMargin = std::clamp(p.v[3], TuneMin[3], TuneMax[3]);
    OptProbCutMargin = std::clamp(p.v[4], TuneMin[4], TuneMax[4]);
    OptFutilityBase = std::clamp(p.v[5], TuneMin[5], TuneMax[5]);
    OptNullMinMaterial = std::clamp(p.v[6], TuneMin[6], TuneMax[6]);
    init_lmr();
}

bool tune_insufficient_material() {
    return !(RootPos.byType[PAWN] | RootPos.byType[ROOK] | RootPos.byType[QUEEN])
        && popcount(RootPos.byType[KNIGHT] | RootPos.byType[BISHOP]) <= 1;
}

// Returns the SPSA '+' player's score: 1 win, 0.5 draw, 0 loss.
double play_tune_game(const TuneParams& plus, const TuneParams& minus,
    int plusSide, int depth, const char* startFen) {
    RootPos.set_fen(startFen);
    TT.clear();
    for (auto& th : Threads) th->clear_history();
    const int maxPlies = 160;
    for (int ply = 0; ply < maxPlies; ++ply) {
        if (RootPos.is_draw(ply) || tune_insufficient_material()) return 0.5;

        Move legal[256];
        int count = RootPos.gen(legal, GEN_ALL), legalCount = 0;
        for (int i = 0; i < count; ++i)
            if (RootPos.legal(legal[i])) legal[legalCount++] = legal[i];
        if (!legalCount) {
            if (!RootPos.in_check()) return 0.5;
            return RootPos.side == plusSide ? 0.0 : 1.0;
        }

        set_tune_params(RootPos.side == plusSide ? plus : minus);
        // Do not let one parameter set inherit the other set's TT/history data.
        TT.clear();
        for (auto& th : Threads) th->clear_history();
        LIM = Limits();
        LIM.depth = depth;
        Pondering = false;
        OptThreads = 1;
        OptMultiPV = 1;
        start_search();
        if (Threads.empty() || Threads[0]->rootMoves.empty()) return 0.5;
        Move best = Threads[0]->rootMoves[0].move;
        if (!best || !RootPos.legal(best)) return 0.5;
        RootPos.do_move(best);
    }
    return 0.5; // adjudicate very long games as draws
}

void save_tuned_params(const TuneParams& p) {
    std::ofstream out("tuned_params.txt");
    if (!out) { puts("info string SPSA: could not write tuned_params.txt"); return; }
    for (int i = 0; i < 7; ++i) out << TuneNames[i] << " = " << p.v[i] << '\n';
    out.close();
    puts("info string SPSA: saved tuned_params.txt");
}

void load_tuned_params() {
    std::ifstream in("tuned_params.txt");
    if (!in) return;
    TuneParams p = get_tune_params();
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string name = line.substr(0, eq);
        while (!name.empty() && name.back() == ' ') name.pop_back();
        size_t first = name.find_first_not_of(' ');
        if (first != std::string::npos) name.erase(0, first);
        int value = std::atoi(line.c_str() + eq + 1);
        for (int i = 0; i < 7; ++i) if (name == TuneNames[i])
            p.v[i] = std::clamp(value, TuneMin[i], TuneMax[i]);
    }
    set_tune_params(p);
    puts("info string SPSA: loaded tuned_params.txt");
}

void wait_search();

void run_native_spsa(int iterations, int pairs, int depth) {
    iterations = std::clamp(iterations, 1, 10000);
    pairs = std::clamp(pairs, 1, 100);
    depth = std::clamp(depth, 1, 20);
    wait_search();
    const bool oldQuiet = QuietSearchOutput;
    const int oldThreads = OptThreads, oldMultiPV = OptMultiPV;
    QuietSearchOutput = true;
    OptThreads = 1;
    OptMultiPV = 1;
    TuneParams theta = get_tune_params();
    std::mt19937 rng((unsigned)std::chrono::high_resolution_clock::now().time_since_epoch().count());
    std::uniform_int_distribution<int> bit(0, 1);
    const char* openings[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10"
    };
    printf("info string SPSA self-play: %d iterations, %d color-paired games/iteration, depth %d\n",
        iterations, pairs * 2, depth);
    for (int iter = 0; iter < iterations; ++iter) {
        TuneParams plus = theta, minus = theta;
        int delta[7];
        double c[7], a[7];
        for (int i = 0; i < 7; ++i) {
            delta[i] = bit(rng) ? 1 : -1;
            c[i] = TuneC[i] / std::pow(iter + 1.0, 0.101);
            a[i] = TuneA[i] / std::pow(iter + 10.0, 0.602);
            int step = std::max(1, (int)std::lround(c[i]));
            plus.v[i] = std::clamp(theta.v[i] + delta[i] * step, TuneMin[i], TuneMax[i]);
            minus.v[i] = std::clamp(theta.v[i] - delta[i] * step, TuneMin[i], TuneMax[i]);
        }
        double points = 0.0;
        for (int g = 0; g < pairs; ++g) {
            const char* fen = openings[(iter * pairs + g) % (sizeof(openings) / sizeof(openings[0]))];
            points += play_tune_game(plus, minus, WHITE, depth, fen);
            points += play_tune_game(plus, minus, BLACK, depth, fen);
        }
        double score = points / (2.0 * pairs);
        for (int i = 0; i < 7; ++i) {
            double grad = (score - 0.5) / (c[i] * delta[i]);
            theta.v[i] = std::clamp((int)std::lround(theta.v[i] + a[i] * grad), TuneMin[i], TuneMax[i]);
        }
        set_tune_params(theta);
        printf("info string SPSA iter %d/%d plus-score %.3f params", iter + 1, iterations, score);
        for (int i = 0; i < 7; ++i) printf(" %s=%d", TuneNames[i], theta.v[i]);
        puts("");
        fflush(stdout);
    }
    set_tune_params(theta);
    save_tuned_params(theta);
    QuietSearchOutput = oldQuiet;
    OptThreads = oldThreads;
    OptMultiPV = oldMultiPV;
    puts("info string SPSA finished. Tuned values are active in this engine session.");
}

void wait_search() { if (SearchThread.joinable()) SearchThread.join(); }

void init_syzygy() {
#ifdef USE_FATHOM
    if (OptSyzPath != "<empty>" && !OptSyzPath.empty()) { tb_init(OptSyzPath.c_str()); TBLargestPieces = TB_LARGEST; printf("info string Syzygy: up to %d-man tablebases\n", TBLargestPieces); }
#else
    if (OptSyzPath != "<empty>") puts("info string Syzygy support not compiled in (build with -DUSE_FATHOM)");
#endif
}

bool OptAllowV16 = true;   // UCI option "AllowExperimentalNet": set false to never try the SFNNv16 loader, even if the old one fails
// Tries the old (HalfKP 256x2-32-32) format first, then the newer SFNNv16 format, on a given path. Returns which one
// loaded ("old", "v16", or "" on failure); on success exactly one of NNUE::loaded / NNUE16::loaded ends up true.
// Exactly one of these ends up true after a successful load; all others are forced false, whichever path succeeded.
void reset_all_nnue_loaded() { NNUE::loaded = NNUE16::loaded = NNUE_SF161Big.loaded = NNUE_SF161Small.loaded = false; }
std::string try_load_path(const std::string& path, std::istream* mem = nullptr, const char* memLabel = nullptr) {
    bool ok;
    if (mem) ok = NNUE::load(*mem);
    else ok = NNUE::load_file(path);
    if (ok) { reset_all_nnue_loaded(); NNUE::loaded = true; return "old"; }
    // Stockfish 16.1 nets: verified byte-exact against the real files, so try them before the experimental one.
    // The hash each instance expects (set at construction) is what tells the big and small nets apart.
    if (mem) { mem->clear(); mem->seekg(0); ok = NNUE_SF161Big.load(*mem); }
    else ok = NNUE_SF161Big.load_file(path);
    if (ok) { reset_all_nnue_loaded(); NNUE_SF161Big.loaded = true; return "SF16.1 big net"; }
    if (mem) { mem->clear(); mem->seekg(0); ok = NNUE_SF161Small.load(*mem); }
    else ok = NNUE_SF161Small.load_file(path);
    if (ok) { reset_all_nnue_loaded(); NNUE_SF161Small.loaded = true; return "SF16.1 small net"; }
    if (OptAllowV16) {
        if (mem) { mem->clear(); mem->seekg(0); ok = NNUE16::load(*mem); }
        else ok = NNUE16::load_file(path);
        if (ok) { reset_all_nnue_loaded(); NNUE16::loaded = true; return "v16 (EXPERIMENTAL - see info string below)"; }
    }
    (void)memLabel;
    return "";
}

void load_nnue() {
    std::string used = OptEvalFile, kind;
    if (OptEvalFile != "<embedded>" && !OptEvalFile.empty()) {          // 1) an external file, if one is named and exists
        kind = try_load_path(OptEvalFile);
        if (kind.empty() && !ExeDir.empty()) {                          // 2) the same name next to the executable
            std::string alt = ExeDir + OptEvalFile;
            kind = try_load_path(alt);
            if (!kind.empty()) used = alt;
        }
    }
#ifdef EMBED_NNUE
    if (kind.empty()) {                                                 // 3) the net compiled into this exe
        struct MemBuf : std::streambuf {
            MemBuf(const char* b, size_t n) { setg(const_cast<char*>(b), const_cast<char*>(b), const_cast<char*>(b) + n); }
            pos_type seekoff(off_type o, std::ios_base::seekdir d, std::ios_base::openmode) override { char* t = d == std::ios_base::beg ? eback() + o : d == std::ios_base::cur ? gptr() + o : egptr() + o; if (t < eback() || t > egptr()) return pos_type(off_type(-1)); setg(eback(), t, egptr()); return pos_type(t - eback()); }
            pos_type seekpos(pos_type p, std::ios_base::openmode m) override { return seekoff(off_type(p), std::ios_base::beg, m); }
        };
        MemBuf mb((const char*)nnue_blob, (size_t)nnue_blob_size); std::istream is(&mb);
        kind = try_load_path("<embedded>", &is);
        used = "<embedded>";
    }
#endif
    if (!kind.empty()) {
        printf("info string NNUE loaded: %s [%s]\n", used.c_str(), kind.c_str());
        if (NNUE16::loaded) puts("info string NOTE: the SFNNv16 net loader is experimental (ported without a reference implementation to "
            "test against) and recomputes from scratch every call, so it is much slower than the old net. Set "
            "AllowExperimentalNet to false to refuse these nets and fall back to material eval instead.");
    }
    else printf("info string ERROR: could not load NNUE file '%s' (using material eval)\n", OptEvalFile.c_str());
    fflush(stdout);
}

const char* BENCH_FENS[] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
    "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
    "2r3k1/5pp1/1p2p1p1/p1b1P3/2P5/1P1R1PP1/P5K1/8 w - - 0 1",
};

void go(std::istringstream& is) {
    if (!NNUE::loaded && !nnue16_is_loaded() && !nnue_sf161_is_loaded()) puts("info string WARNING: NNUE net NOT loaded - playing with material-only eval! Set EvalFile to the full path of your .nnue file");
    wait_search();
    LIM = Limits();
    std::string t;
    while (is >> t) {
        i64 v;
        if (t == "wtime") { is >> v; LIM.time[0] = v; LIM.timeGiven = true; }
        else if (t == "btime") { is >> v; LIM.time[1] = v; LIM.timeGiven = true; }
        else if (t == "winc") { is >> v; LIM.inc[0] = v; }
        else if (t == "binc") { is >> v; LIM.inc[1] = v; }
        else if (t == "movestogo") is >> LIM.movestogo; else if (t == "movetime") is >> LIM.movetime;
        else if (t == "depth") is >> LIM.depth; else if (t == "nodes") is >> LIM.nodes; else if (t == "mate") is >> LIM.mate;
        else if (t == "infinite") LIM.infinite = true; else if (t == "ponder") LIM.ponder = true;
        else if (t == "searchmoves") { std::string m; std::streampos p; while (p = is.tellg(), is >> m) { Move mv = parse_move(RootPos, m); if (!mv) { is.seekg(p); break; } LIM.searchmoves.push_back(mv); } is.clear(); }
    }
    Pondering = LIM.ponder;
    SearchThread = std::thread(start_search);
}

void uci_loop() {
    std::string line, tok;
    RootPos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    while (std::getline(std::cin, line)) {
        std::istringstream is(line);
        is >> tok;
        if (tok == "uci") {
            puts("id name StockZero experimental 0.1\nid author StockZero project");
            printf("option name Hash type spin default 64 min 1 max 65536\noption name Threads type spin default 1 min 1 max 512\n"
                "option name MultiPV type spin default 1 min 1 max 256\noption name Ponder type check default true\noption name AdaptiveTime type check default true\n"
                "option name Move Overhead type spin default 30 min 0 max 5000\noption name EvalFile type string default %s\n"
                "option name SyzygyPath type string default <empty>\noption name SyzygyProbeDepth type spin default 1 min 1 max 100\n"
                "option name NullMoveMinMaterial type spin default 1300 min 0 max 8000\n"
                "option name LMROffset type spin default 75 min 0 max 200\n"
                "option name LMRDivisor type spin default 225 min 100 max 500\n"
                "option name RazorMargin type spin default 450 min 100 max 1000\n"
                "option name ReverseFutilityMargin type spin default 130 min 50 max 300\n"
                "option name ProbCutMargin type spin default 190 min 50 max 400\n"
                "option name FutilityBase type spin default 140 min 50 max 300\n"
                "option name AllowExperimentalNet type check default true\n"
                "option name UseMCTS type check default true\n"
                "option name AdaptiveMCTS type check default true\n"
                "option name MCTSSimulations type spin default 256 min 0 max 100000\n"
                "option name Clear Hash type button\n", OptEvalFile.c_str());
            puts("uciok");
        }
        else if (tok == "isready") puts("readyok");
        else if (tok == "help") puts("info string StockZero: PVS + NNUE with experimental root MCTS; options UseMCTS and MCTSSimulations. Native tuner: tune <iterations> <paired-games-per-iteration> <depth>");
        else if (tok == "ucinewgame") { wait_search(); TT.clear(); for (auto& t : Threads) t->clear_history(); }
        else if (tok == "setoption") {
            std::string w, name, val;
            is >> w;
            while (is >> w && w != "value") name += (name.empty() ? "" : " ") + w;
            std::getline(is, val); while (!val.empty() && val[0] == ' ') val.erase(0, 1);
            wait_search();
            auto I = [&] { return atoi(val.c_str()); };
            if (name == "Hash") { OptHash = std::max(1, I()); TT.resize(OptHash); }
            else if (name == "Threads") OptThreads = std::clamp(I(), 1, 512);
            else if (name == "MultiPV") OptMultiPV = std::clamp(I(), 1, 256);
            else if (name == "Ponder") OptPonder = val == "true";
            else if (name == "AdaptiveTime") OptAdaptiveTime = val == "true";
            else if (name == "Move Overhead") OptOverhead = I();
            else if (name == "SyzygyProbeDepth") OptSyzProbeDepth = I();
            else if (name == "NullMoveMinMaterial") OptNullMinMaterial = std::clamp(I(), 0, 8000);
            else if (name == "LMROffset") { OptLMROffset = std::clamp(I(), 0, 200); init_lmr(); }
            else if (name == "LMRDivisor") { OptLMRDivisor = std::clamp(I(), 100, 500); init_lmr(); }
            else if (name == "RazorMargin") OptRazorMargin = std::clamp(I(), 100, 1000);
            else if (name == "ReverseFutilityMargin") OptReverseFutilityMargin = std::clamp(I(), 50, 300);
            else if (name == "ProbCutMargin") OptProbCutMargin = std::clamp(I(), 50, 400);
            else if (name == "FutilityBase") OptFutilityBase = std::clamp(I(), 50, 300);
            else if (name == "SyzygyPath") { OptSyzPath = val; init_syzygy(); }
            else if (name == "EvalFile") { OptEvalFile = val; load_nnue(); }
            else if (name == "AllowExperimentalNet") { OptAllowV16 = val == "true"; load_nnue(); }
            else if (name == "UseMCTS") OptUseMCTS = val == "true";
            else if (name == "AdaptiveMCTS") OptAdaptiveMCTS = val == "true";
            else if (name == "MCTSSimulations") OptMCTSSimulations = std::clamp(I(), 0, 100000);
            else if (name == "Clear Hash") TT.clear();
        }
        else if (tok == "position") {
            wait_search();
            std::string sub, fen; is >> sub;
            if (sub == "startpos") fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
            else if (sub == "fen") { std::string w; while (is >> w && w != "moves") fen += w + " "; }
            if (!RootPos.set_fen(fen)) { puts("info string bad fen"); continue; }
            std::string rest = line; size_t mp = rest.find(" moves ");
            if (mp != std::string::npos) {
                std::istringstream ms(rest.substr(mp + 7)); std::string m;
                while (ms >> m) { Move mv = parse_move(RootPos, m); if (!mv) break; RootPos.do_move(mv); }
            }
        }
        else if (tok == "tune") { int it = 10, pairs = 2, dep = 5; is >> it >> pairs >> dep; run_native_spsa(it, pairs, dep); }
        else if (tok == "go") go(is);
        else if (tok == "stop") { Stop = true; Pondering = false; wait_search(); }
        else if (tok == "ponderhit") { Pondering = false; StartTime = now_ms(); }
        else if (tok == "quit") { Stop = true; Pondering = false; wait_search(); break; }
        else if (tok == "d") {
            const char* pcs = ".PNBRQK..pnbrqk";
            std::string fen;
            puts("\n +---+---+---+---+---+---+---+---+");
            for (int r = 7; r >= 0; r--) {
                std::string row = " |", fr; int e = 0;
                for (int f = 0; f < 8; f++) {
                    int pc = RootPos.board[r * 8 + f];
                    row += std::string(" ") + pcs[pc] + " |";
                    if (!pc) e++; else { if (e) fr += char('0' + e); e = 0; fr += pcs[pc]; }
                }
                if (e) fr += char('0' + e);
                fen += fr + (r ? "/" : "");
                printf("%s %d\n +---+---+---+---+---+---+---+---+\n", row.c_str(), r + 1);
            }
            puts("   a   b   c   d   e   f   g   h\n");
            int c = RootPos.castling();
            std::string cs = std::string(c & 1 ? "K" : "") + (c & 2 ? "Q" : "") + (c & 4 ? "k" : "") + (c & 8 ? "q" : "");
            std::string eps = RootPos.ep() >= 0 ? std::string() + char('a' + (RootPos.ep() & 7)) + char('1' + (RootPos.ep() >> 3)) : "-";
            printf("Fen: %s %c %s %s %d %d\n", fen.c_str(), RootPos.side == WHITE ? 'w' : 'b', cs.empty() ? "-" : cs.c_str(), eps.c_str(), RootPos.rule50(), RootPos.sp / 2 + 1);
            printf("Key: %016llX\nCheckers:", (unsigned long long)RootPos.key());
            U64 ck = RootPos.checkers(); while (ck) { Move tmp = mk(pop_lsb(ck), 0); printf(" %c%c", 'a' + (mfrom(tmp) & 7), '1' + (mfrom(tmp) >> 3)); }
            puts("");
        }
        else if (tok == "gui") {   // machine-readable state for GUIs: board (rank 8->1), side, check, repetition/50-move/insufficient material, legal moves
            const char* pcs = ".PNBRQK..pnbrqk";
            std::string b;
            for (int r = 7; r >= 0; r--) for (int f = 0; f < 8; f++) b += pcs[RootPos.board[r * 8 + f]];
            Move ml[256]; int n = RootPos.gen(ml, GEN_ALL);
            std::string lg;
            for (int i = 0; i < n; i++) if (RootPos.legal(ml[i])) lg += " " + move_str(ml[i]);
            int reps = 0; for (int i = 0; i <= RootPos.sp; i++) if (RootPos.st[i].key == RootPos.key()) reps++;
            int insuf = !(RootPos.byType[PAWN] | RootPos.byType[ROOK] | RootPos.byType[QUEEN]) && popcount(RootPos.byType[KNIGHT] | RootPos.byType[BISHOP]) <= 1;
            printf("gui board %s side %c check %d reps %d fifty %d insuf %d legal%s\n", b.c_str(), RootPos.side == WHITE ? 'w' : 'b', (int)RootPos.in_check(), reps, RootPos.rule50(), insuf, lg.c_str());
        }
        else if (tok == "eval") printf("info string eval (side to move) = %d cp\n", RootPos.evaluate() * 100 / PAWN_CP);
        else if (tok == "perft") { int d = 1; is >> d; i64 t0 = now_ms(); U64 n = perft(RootPos, d); i64 el = std::max<i64>(1, now_ms() - t0); printf("nodes %llu time %lld nps %lld\n", (unsigned long long)n, (long long)el, (long long)(n * 1000 / el)); }
        else if (tok == "bench") {
            int d = 8; is >> d;
            U64 total = 0;
            i64 t0 = now_ms();
            wait_search();

            // A bench run should measure alpha-beta itself, not root MCTS startup.
            const bool oldMCTS = OptUseMCTS;
            const bool oldQuiet = QuietSearchOutput;
            OptUseMCTS = false;
            QuietSearchOutput = true;

            int positionIndex = 0;
            for (const char* fen : BENCH_FENS) {
                ++positionIndex;
                RootPos.set_fen(fen);
                TT.clear();
                for (auto& t : Threads) t->clear_history();

                LIM = Limits();
                LIM.depth = std::clamp(d, 1, MAX_PLY - 2);
                Pondering = false;

                const i64 positionStart = now_ms();
                start_search();
                const i64 positionMs = std::max<i64>(1, now_ms() - positionStart);
                const U64 positionNodes = total_nodes();
                total += positionNodes;

                printf("bench position %d: %llu nodes, %lld ms, %lld nps\n",
                    positionIndex,
                    (unsigned long long)positionNodes,
                    (long long)positionMs,
                    (long long)(positionNodes * 1000 / positionMs));
            }

            OptUseMCTS = oldMCTS;
            QuietSearchOutput = oldQuiet;

            const i64 elapsed = std::max<i64>(1, now_ms() - t0);
            printf("\n===========================\nAlpha-beta depth : %d\nMCTS             : disabled for benchmark\nTotal time (ms)  : %lld\nNodes searched   : %llu\nNodes/second     : %lld\n",
                d, (long long)elapsed, (unsigned long long)total,
                (long long)(total * 1000 / elapsed));
        }
        fflush(stdout);
        tok.clear();
    }
}

static void detect_hardware_defaults() {
    unsigned int cores = std::thread::hardware_concurrency();
    if (cores > 0) {
        // Leave 1-2 cores free for system responsiveness, like Stockfish's default GUI recommendation.
        int suggested = (int)cores - 2;
        if (suggested < 1) suggested = 1;
        OptThreads = std::clamp(suggested, 1, 512);
    }

    uint64_t ram_mb = 0;
#ifdef _WIN32
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) {
        ram_mb = status.ullTotalPhys / (1024 * 1024);
    }
#elif defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
    long pages = sysconf(_SC_PHYS_PAGES);
    long page_size = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page_size > 0) {
        ram_mb = (uint64_t)pages * page_size / (1024 * 1024);
    }
#endif

    if (ram_mb > 0) {
        // Recommend ~25% of total system RAM for TT, bounded between 16MB and 16384MB, power of two rounded down.
        uint64_t target_mb = ram_mb / 4;
        if (target_mb < 16) target_mb = 16;
        if (target_mb > 16384) target_mb = 16384;
        // Find highest power of two <= target_mb
        int pow2_mb = 16;
        while (pow2_mb * 2 <= (int)target_mb) pow2_mb *= 2;
        OptHash = pow2_mb;
    }
}

