int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    detect_hardware_defaults();
    init_tables();
    NNUE16::init_tables();
    load_tuned_params();
    init_lmr();
    TT.resize(OptHash);
    Threads.emplace_back(new Thread(0));
#ifdef EMBED_NNUE
    OptEvalFile = "<embedded>";
#endif
    for (int i = 1; i + 1 < argc; i++) if (std::string(argv[i]) == "--eval") OptEvalFile = argv[i + 1];
    { std::string a0 = argv[0]; size_t p = a0.find_last_of("/\\"); if (p != std::string::npos) ExeDir = a0.substr(0, p + 1); }
    load_nnue();
    if (argc > 1 && std::string(argv[1]) == "bench") { std::istringstream is(argc > 2 ? std::string(argv[2]) : "8"); RootPos.set_fen("startpos"); std::istringstream cmd("bench " + (argc > 2 ? std::string(argv[2]) : std::string("8"))); std::string t, d; cmd >> t; int dd = 8; cmd >> dd; U64 total = 0; i64 t0 = now_ms(); for (const char* fen : BENCH_FENS) { RootPos.set_fen(fen); TT.clear(); LIM = Limits(); LIM.depth = dd; Pondering = false; start_search(); total += total_nodes(); } i64 el = std::max<i64>(1, now_ms() - t0); printf("\nTotal time (ms) : %lld\nNodes searched  : %llu\nNodes/second    : %lld\n", (long long)el, (unsigned long long)total, (long long)(total * 1000 / el)); return 0; }
    uci_loop();
    return 0;
}
