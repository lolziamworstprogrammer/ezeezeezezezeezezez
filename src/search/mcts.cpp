// MCTS nodes, expansion, selection, simulations, and root integration.
// Compiled into the single engine translation unit by ../amalgamate.py.
struct MCTSNode {
    MCTSNode* parent = nullptr;
    Move move = 0;
    int side = WHITE;
    int visits = 0;
    double valueSum = 0.0; // always from the root side's perspective
    double valueSqSum = 0.0;
    float prior = 1.0f;
    bool expanded = false;
    std::vector<std::pair<Move, float>> unexpanded;
    std::vector<MCTSNode*> children;
};

static float mcts_move_weight(const Position& p, Move m) {
    float score = 0.0f;
    int victim = mtype(m) == EP ? PAWN : ptype(p.board[mto(m)]);
    if (victim) score += 0.7f + std::min(1.0f, PieceValue[victim] / 2600.0f);
    if (mtype(m) == PROMO) score += 1.5f + PieceValue[mpromo(m)] / 2600.0f;
    if (p.gives_check(m)) score += 0.8f;
    if (!victim && mtype(m) != PROMO) {
        int f = mfrom(m), t = mto(m);
        int center = 6 - (std::abs(3 - (t & 7)) + std::abs(3 - (t >> 3)));
        score += 0.035f * center;
        if (ptype(p.board[f]) == KNIGHT || ptype(p.board[f]) == BISHOP) score += 0.08f;
    }
    return score;
}

static float mcts_pvs_prior(
    Thread& worker,
    const Position& pos,
    Move move,
    int depth = 2
) {
    // Run a genuine shallow alpha-beta/PVS search from the child position.
    // The returned score is converted back to the root side's perspective.
    worker.pos.copy_from(pos);
    worker.pos.do_move(move);

    for (auto& frame : worker.stackArr) {
        frame = Stack();
        frame.cont = &worker.cont[0][0][0];
    }
    worker.pvIdx = 0;
    worker.nmpMinPly = 0;
    worker.selDepth = 0;

    const Value childScore =
        worker.search<false>(-INF, INF, depth, 1, false);
    const double rootScore =
        -(double)childScore * 100.0 / PAWN_CP;

    return (float)rootScore;
}

static void mcts_expand(
    MCTSNode& node,
    Position& pos,
    bool root,
    const std::vector<RootMove>& rootMoves,
    Thread& worker,
    i64 deadline = 0
) {
    node.expanded = true;

    if (root) {
        std::vector<std::pair<Move, float>> moves;
        std::vector<double> scores(rootMoves.size(), 0.0);
        std::vector<size_t> candidateOrder(rootMoves.size());

        moves.reserve(rootMoves.size());

        // Stage 1: cheaply evaluate every legal root move with NNUE.
        // Scores are stored from the root side's perspective.
        for (size_t i = 0; i < rootMoves.size(); ++i) {
            worker.pos.copy_from(pos);
            worker.pos.do_move(rootMoves[i].move);
            scores[i] = -(double)worker.pos.evaluate() * 100.0 / PAWN_CP;
            candidateOrder[i] = i;
        }

        // Stage 2: only spend PVS work on the strongest NNUE candidates.
        std::stable_sort(
            candidateOrder.begin(),
            candidateOrder.end(),
            [&](size_t a, size_t b) { return scores[a] > scores[b]; }
        );

        const size_t candidateCount = std::min<size_t>(
            rootMoves.size(), 3
        );

        // Stage 3: replace the cheap estimate with a genuine shallow PVS
        // score for each selected candidate. Check the shared MCTS deadline
        // before every search so unsearched moves keep their NNUE estimate.
        size_t pvsScored = 0;
        for (size_t j = 0; j < candidateCount; ++j) {
            if (Stop.load(std::memory_order_relaxed) ||
                (deadline && now_ms() >= deadline))
                break;

            const size_t index = candidateOrder[j];
            scores[index] = mcts_pvs_prior(
                worker, pos, rootMoves[index].move, 2
            );
            ++pvsScored;
        }

        // Stage 4: use PVS scores for searched candidates and retain NNUE
        // scores for every other move, then normalize the full move set.
        double maxScore = *std::max_element(scores.begin(), scores.end());
        double total = 0.0;

        for (size_t i = 0; i < rootMoves.size(); ++i) {
            const double exponent = std::clamp(
                (scores[i] - maxScore) / 180.0,
                -10.0,
                0.0
            );
            const float prior = (float)std::exp(exponent);
            moves.emplace_back(rootMoves[i].move, prior);
            total += prior;
        }

        if (total > 0.0) {
            for (auto& entry : moves)
                entry.second = (float)(entry.second / total);
        }

        if (!QuietSearchOutput)
            printf("info string StockZero MCTS priors: NNUE %zu moves, PVS %zu/%zu candidates\\n",
                rootMoves.size(), pvsScored, candidateCount);

        node.unexpanded = std::move(moves);
    }
    else {
        Move ml[256];
        int n = pos.gen(ml, GEN_ALL);

        std::vector<std::pair<Move, float>> moves;
        moves.reserve(n);

        float total = 0.0f;

        for (int i = 0; i < n; ++i) {
            if (!pos.legal(ml[i]))
                continue;

            float weight = std::exp(std::clamp(
                mcts_move_weight(pos, ml[i]),
                -2.0f,
                3.0f
            ));

            moves.emplace_back(ml[i], weight);
            total += weight;
        }

        if (total > 0.0f) {
            for (auto& entry : moves)
                entry.second /= total;
        }

        node.unexpanded = std::move(moves);
    }
}
static double mcts_leaf_value(
    Thread& worker,
    const Position& pos,
    int rootSide,
    int ply,
    int depth
) {
    // MCTS may evaluate hundreds of leaves per move. Running a depth-3 PVS
    // search at every leaf turns the tree into hundreds of miniature searches.
    // Use the incremental NNUE evaluation directly; only generate legal moves
    // in check, where we must distinguish checkmate from an ordinary leaf.
    (void)worker;
    (void)depth;

    if (pos.is_draw(ply))
        return 0.0;

    // Detect every terminal position, not only checkmate. A stalemate is
    // also terminal and must score as a draw rather than receiving an NNUE
    // evaluation that may incorrectly reward the side with extra material.
    Move moves[256];
    const int n = pos.gen(moves, GEN_ALL);
    bool hasLegalMove = false;
    for (int i = 0; i < n; ++i) {
        if (pos.legal(moves[i])) {
            hasLegalMove = true;
            break;
        }
    }
    if (!hasLegalMove) {
        if (!pos.in_check())
            return 0.0;
        return pos.side == rootSide ? -1.0 : 1.0;
    }

    double cp = (double)pos.evaluate() * 100.0 / PAWN_CP;
    if (pos.side != rootSide)
        cp = -cp;
    return std::tanh(cp / 650.0);
}

static void run_root_mcts(const Position& rootPos, std::vector<RootMove>& rootMoves,
    int simulations, bool timeLimited) {
    if (simulations <= 0 || rootMoves.size() < 2) return;
    const int rootSide = rootPos.side;
    std::mt19937_64 rng(rootPos.key() ^ (U64)simulations ^ 0x53544F434B5A4552ULL);
    MCTSNode root;
    root.side = rootSide;
    Position sim(1024);
    sim.copy_from(rootPos);
    std::deque<MCTSNode> nodeArena;

    // Keep the MCTS helper worker alive across searches instead of allocating
    // and destroying its large history tables on every move.
    static std::unique_ptr<Thread> leafWorker = std::make_unique<Thread>(1);

    // Start the clock before root PVS-prior generation. Those searches are
    // part of MCTS work and must consume the same budget as simulations.
    const i64 began = now_ms();
    // Reserve at most 10% of the clock for MCTS. Fixed-depth/infinite
    // searches still get a small hard startup budget instead of unbounded
    // MCTS work before iterative-deepening PVS begins.
    const i64 budget = timeLimited
        ? std::max<i64>(1, MaximumTime / 10)
        : 25;
    const i64 deadline = began + budget;
    mcts_expand(
        root,
        sim,
        true,
        rootMoves,
        *leafWorker,
        deadline
    );
    int completed = 0;

    for (int it = 0; it < simulations; ++it) {
        if (Stop.load(std::memory_order_relaxed)) break;
        if (now_ms() >= deadline) break;
        MCTSNode* node = &root;
        int ply = 0;

        while (node->expanded && node->unexpanded.empty() && !node->children.empty() && ply < 64) {
            const double sign = node->side == rootSide ? 1.0 : -1.0;
            const double rootN = std::sqrt((double)std::max(1, node->visits));
            const double mean = node->visits
                ? node->valueSum / node->visits : 0.0;
            const double variance = node->visits
                ? std::max(0.0, node->valueSqSum / node->visits - mean * mean)
                : 1.0;
            // Increase exploration when outcomes at this node are uncertain;
            // settle toward the base constant as the value estimate stabilizes.
            const double cpuct = 1.10 + 0.65 * std::sqrt(variance);
            MCTSNode* best = nullptr;
            double bestScore = -1e100;
            for (MCTSNode* child : node->children) {
                double q = child->visits ? child->valueSum / child->visits : 0.0;
                double u = cpuct * child->prior * rootN / (1.0 + child->visits);
                double score = sign * q + u;
                if (score > bestScore) { bestScore = score; best = child; }
            }
            if (!best) break;
            sim.do_move(best->move);
            node = best;
            ++ply;
            if (sim.is_draw(ply)) break;
        }

        double value = 0.0;
        if (sim.is_draw(ply)) {
            value = 0.0;
        }
        else if (ply >= 64) {
            value = mcts_leaf_value(*leafWorker, sim, rootSide, ply, 3);
        }
        else {
            if (!node->expanded) mcts_expand(
                *node,
                sim,
                false,
                rootMoves,
                *leafWorker
            );
            if (node->unexpanded.empty()) {
                value = mcts_leaf_value(*leafWorker, sim, rootSide, ply, 3);
            }
            else {
                // Sample an unexpanded move by its normalized prior.
                double r = std::generate_canonical<double, 32>(rng), acc = 0.0;
                size_t chosen = node->unexpanded.size() - 1;
                for (size_t j = 0; j < node->unexpanded.size(); ++j) {
                    acc += node->unexpanded[j].second;
                    if (r <= acc) { chosen = j; break; }
                }
                Move m = node->unexpanded[chosen].first;
                float prior = node->unexpanded[chosen].second;
                node->unexpanded[chosen] = node->unexpanded.back();
                node->unexpanded.pop_back();
                sim.do_move(m);
                ++ply;
                nodeArena.emplace_back();
                MCTSNode* childRaw = &nodeArena.back();
                childRaw->parent = node;
                childRaw->move = m;
                childRaw->side = sim.side;
                childRaw->prior = prior;
                node->children.emplace_back(childRaw);
                node = childRaw;
                value = mcts_leaf_value(*leafWorker, sim, rootSide, ply, 3);
            }
        }

        for (MCTSNode* cur = node; cur; cur = cur->parent) {
            ++cur->visits;
            cur->valueSum += value;
            cur->valueSqSum += value * value;
        }
        ++completed;

        // Undo every move made during this simulation. Position::undo_move()
        // restores board, side-to-move, and the prior NNUE accumulator state.
        for (int undo = 0; undo < ply; ++undo)
            sim.undo_move();
    }

    if (root.children.empty()) return;

    // Preserve MCTS visit counts on root moves so alpha-beta can use them
    // as a tie-breaker throughout iterative deepening. Alpha-beta scores
    // and previous-iteration scores always take priority.
    for (RootMove& rm : rootMoves) {
        rm.mctsVisits = 0;
        for (const MCTSNode* child : root.children) {
            if (child->move == rm.move) {
                rm.mctsVisits = child->visits;
                break;
            }
        }
    }

    std::stable_sort(rootMoves.begin(), rootMoves.end(),
        [](const RootMove& a, const RootMove& b) {
            return a.mctsVisits > b.mctsVisits;
        });
    if (!QuietSearchOutput)
        printf("info string StockZero PUCT: %d/%d simulations, shallow-PVS root priors\n", completed, simulations);
}

// ----------------------------------------------------------------------------
//  Search driver / UCI
// ----------------------------------------------------------------------------
Position RootPos(8192);
std::thread SearchThread;

void setup_time(int us) {
    StartTime = now_ms();
    UseTime = false;
    if (LIM.infinite) return;
    if (LIM.movetime) { UseTime = true; OptimumTime = MaximumTime = std::max<i64>(1, LIM.movetime - OptOverhead); return; }
    if (LIM.timeGiven) {   // a clock was sent: even 0 or negative means 'move now', never 'think forever'
        UseTime = true;
        i64 mtg = LIM.movestogo ? std::min(LIM.movestogo, 50) : 40;
        i64 avail = std::max<i64>(1, LIM.time[us] - OptOverhead);
        OptimumTime = std::min<i64>(avail * 8 / 10, avail / mtg + LIM.inc[us] * 3 / 4);
        if (OptPonder) OptimumTime += OptimumTime / 4;
        MaximumTime = std::min<i64>(avail * 8 / 10, OptimumTime * 2);
        OptimumTime = std::max<i64>(1, std::min(OptimumTime, MaximumTime));
    }
}

void start_search() {
    Stop = false; TT.gen++; TBHits = 0;
    int us = RootPos.side;
    std::vector<RootMove> rms;
    {
        Move ml[256]; int n = RootPos.gen(ml, GEN_ALL);
        for (int i = 0; i < n; i++) {
            if (!RootPos.legal(ml[i])) continue;
            if (!LIM.searchmoves.empty() && std::find(LIM.searchmoves.begin(), LIM.searchmoves.end(), ml[i]) == LIM.searchmoves.end()) continue;
            RootMove rm; rm.move = ml[i]; rms.push_back(rm);
        }
    }
    if (rms.empty()) { puts("info depth 0 score mate 0"); puts("bestmove 0000"); fflush(stdout); return; }
#ifdef USE_FATHOM
    if (TBLargestPieces && popcount(RootPos.occ()) <= TBLargestPieces && !RootPos.castling()) {
        unsigned res[TB_MAX_MOVES];
        unsigned r = tb_probe_root(RootPos.byColor[0], RootPos.byColor[1], RootPos.byType[KING], RootPos.byType[QUEEN], RootPos.byType[ROOK], RootPos.byType[BISHOP],
            RootPos.byType[KNIGHT], RootPos.byType[PAWN], RootPos.rule50(), 0, RootPos.ep() < 0 ? 0 : RootPos.ep(), us == WHITE, res);
        if (r != TB_RESULT_FAILED) {
            unsigned wdl0 = TB_GET_WDL(res[0]), dtz0 = TB_GET_DTZ(res[0]);
            std::vector<RootMove> keep;
            for (int i = 0; i < TB_MAX_MOVES && res[i] != TB_RESULT_FAILED; i++) {
                if (TB_GET_WDL(res[i]) != wdl0 || (wdl0 == TB_WIN && TB_GET_DTZ(res[i]) != dtz0)) continue;
                unsigned pr = TB_GET_PROMOTES(res[i]);
                int pt = pr == TB_PROMOTES_QUEEN ? QUEEN : pr == TB_PROMOTES_ROOK ? ROOK : pr == TB_PROMOTES_BISHOP ? BISHOP : pr == TB_PROMOTES_KNIGHT ? KNIGHT : 0;
                for (auto& rm : rms) if (mfrom(rm.move) == (int)TB_GET_FROM(res[i]) && mto(rm.move) == (int)TB_GET_TO(res[i]) && (mtype(rm.move) == PROMO ? mpromo(rm.move) : 0) == pt) keep.push_back(rm);
            }
            if (!keep.empty()) { rms = keep; TBHits += rms.size(); }
        }
    }
#endif
    setup_time(us);

    const RootComplexityFeatures rootFeatures =
        measure_root_complexity(RootPos, rms);

    SearchComplexity = estimate_root_complexity(RootPos, rms);

    const int mctsBudget = choose_mcts_budget(
        RootPos, rootFeatures, SearchComplexity, OptMCTSSimulations
    );
    if (OptUseMCTS && mctsBudget > 0) {
        if (!QuietSearchOutput)
            printf("info string StockZero adaptive PUCT: complexity %.2f, simulations %d/%d\n",
                SearchComplexity, mctsBudget, OptMCTSSimulations);
        //gang gang hahahahah
        run_root_mcts(RootPos, rms, mctsBudget, UseTime);
    }
    while ((int)Threads.size() < OptThreads) Threads.emplace_back(new Thread((int)Threads.size()));
    while ((int)Threads.size() > OptThreads) Threads.pop_back();
    for (auto& t : Threads) { t->pos.copy_from(RootPos); t->rootMoves = rms; t->nodes = 0; t->completedDepth = 0; }
    std::vector<std::thread> helpers;
    for (size_t i = 1; i < Threads.size(); i++) helpers.emplace_back([i] { Threads[i]->iterate(); });
    Threads[0]->iterate();
    while (!Stop && (Pondering || LIM.infinite)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Stop = true;
    for (auto& h : helpers) h.join();
    Thread* best = Threads[0].get();
    for (auto& t : Threads) if (t->completedDepth > best->completedDepth && t->rootMoves[0].score >= best->rootMoves[0].score - 20 && t->rootMoves[0].score != -INF) best = t.get();
    if (best != Threads[0].get()) best->print_info(best->completedDepth);
    const RootMove& rm = best->rootMoves[0];
    std::string out = "bestmove " + move_str(rm.move);
    if (rm.pv.size() > 1) out += " ponder " + move_str(rm.pv[1]);
    if (!QuietSearchOutput) { puts(out.c_str()); fflush(stdout); }
}


// ----------------------------------------------------------------------------
// Native SPSA tuner. It pits two perturbed parameter sets against each other
// in paired self-play games (each set gets White once), then updates all
// parameters simultaneously. This is a compact local tuner, not a replacement
// for large distributed Fishtest runs.
// ----------------------------------------------------------------------------
