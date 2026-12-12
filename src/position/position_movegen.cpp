// Position/state representation, make/undo, legality, and move generation.
// Compiled into the single engine translation unit by ../amalgamate.py.
//  Position
// ----------------------------------------------------------------------------
struct Position;
bool nnue16_is_loaded();              // wrappers defined after nnue16.hpp / nnue_sf161.hpp are included below (they need
int nnue16_eval(const Position&);     // the full Position type, so can't be included before Position is defined, but
bool nnue_sf161_is_loaded();          // Position::evaluate() needs them)
int nnue_sf161_eval(const Position&);

struct StateInfo {
    U64 key, checkers, blockers[2];
    U64 attackMap[2];
    bool attackMapValid;
    int castling, ep, rule50, captured;
    Move move;
    alignas(32) int16_t acc[2][NNUE::H];
};

struct Position
{
    int board[64];
    U64 byType[7], byColor[2];
    int side, sp;
    std::vector<StateInfo> st;

    explicit Position(size_t cap = 1024) : st(cap) { clear(); }
    void clear() { memset(board, 0, sizeof board); memset(byType, 0, sizeof byType); memset(byColor, 0, sizeof byColor); side = WHITE; sp = 0; memset(&st[0], 0, offsetof(StateInfo, acc)); st[0].ep = -1; }

    U64 key() const { return st[sp].key; }
    int castling() const { return st[sp].castling; }
    int ep() const { return st[sp].ep; }
    int rule50() const { return st[sp].rule50; }
    U64 checkers() const { return st[sp].checkers; }
    bool in_check() const { return st[sp].checkers != 0; }
    U64 occ() const { return byColor[0] | byColor[1]; }
    U64 pieces(int c, int pt) const { return byType[pt] & byColor[c]; }
    int king(int c) const { return lsb(pieces(c, KING)); }
    int npm(int c) const { int v = 0; for (int pt = KNIGHT; pt <= QUEEN; pt++) v += PieceValue[pt] * popcount(pieces(c, pt)); return v; }   // non-pawn material
    bool has_nonpawn(int c) const { return (byColor[c] & ~(byType[PAWN] | byType[KING])) != 0; }

    void put(int pc, int s) { board[s] = pc; byType[ptype(pc)] |= bb(s); byColor[pcolor(pc)] |= bb(s); }
    void remove(int s) { int pc = board[s]; board[s] = 0; byType[ptype(pc)] &= ~bb(s); byColor[pcolor(pc)] &= ~bb(s); }
    void move_piece(int f, int t) { int pc = board[f]; remove(f); put(pc, t); }

    U64 attackers_to(int s, U64 o) const {
        return (PawnAtt[BLACK][s] & pieces(WHITE, PAWN)) | (PawnAtt[WHITE][s] & pieces(BLACK, PAWN)) | (KnightAtt[s] & byType[KNIGHT]) |
            (KingAtt[s] & byType[KING]) | (bishop_att(s, o) & (byType[BISHOP] | byType[QUEEN])) | (rook_att(s, o) & (byType[ROOK] | byType[QUEEN]));
    }
    U64 attacks_by(int by) const {
        StateInfo& state = const_cast<StateInfo&>(st[sp]);
        if (!state.attackMapValid) {
            state.attackMap[WHITE] = state.attackMap[BLACK] = 0;
            for (int color = WHITE; color <= BLACK; ++color) {
                U64 piecesOfSide = byColor[color];
                while (piecesOfSide) {
                    int from = pop_lsb(piecesOfSide);
                    int pc = board[from];
                    U64 attacks = 0;
                    switch (ptype(pc)) {
                    case PAWN:   attacks = PawnAtt[color][from]; break;
                    case KNIGHT: attacks = KnightAtt[from]; break;
                    case BISHOP: attacks = bishop_att(from, occ()); break;
                    case ROOK:   attacks = rook_att(from, occ()); break;
                    case QUEEN:  attacks = bishop_att(from, occ()) | rook_att(from, occ()); break;
                    case KING:   attacks = KingAtt[from]; break;
                    default: break;
                    }
                    state.attackMap[color] |= attacks;
                }
            }
            state.attackMapValid = true;
        }
        return state.attackMap[by];
    }
    bool attacked_by(int s, int by) const {
        return (attacks_by(by) & bb(s)) != 0;
    }

    void refresh(StateInfo& s, int persp) const {
        if (!NNUE::loaded) return;
        memcpy(s.acc[persp], NNUE::ftB, sizeof NNUE::ftB);
        int ks = king(persp);
        U64 b = occ() & ~byType[KING];
        while (b) { int q = pop_lsb(b); NNUE::add(s.acc[persp], NNUE::index(persp, ks, board[q], q)); }
    }

    bool set_fen(const std::string& fen) {
        clear();
        std::istringstream is(fen);
        std::string pp, sd, ca, eps;
        int r50 = 0, fm = 1;
        if (!(is >> pp >> sd)) return false;
        is >> ca >> eps >> r50 >> fm;
        int r = 7, f = 0;
        for (char c : pp) {
            if (c == '/') { r--; f = 0; }
            else if (isdigit((unsigned char)c)) f += c - '0';
            else {
                const char* ps = "pnbrqk";
                const char* p = strchr(ps, tolower(c));
                if (!p || r < 0 || f > 7) return false;
                put(make_piece(isupper((unsigned char)c) ? WHITE : BLACK, (int)(p - ps) + 1), r * 8 + f);
                f++;
            }
        }
        if (!pieces(WHITE, KING) || !pieces(BLACK, KING)) return false;
        side = sd == "b" ? BLACK : WHITE;
        StateInfo& s = st[0];
        s.castling = 0;
        for (char c : ca) { if (c == 'K') s.castling |= 1; else if (c == 'Q') s.castling |= 2; else if (c == 'k') s.castling |= 4; else if (c == 'q') s.castling |= 8; }
        s.ep = -1;
        if (eps.size() == 2 && eps[0] >= 'a' && eps[0] <= 'h') {
            int e = (eps[1] - '1') * 8 + (eps[0] - 'a');
            if (PawnAtt[side ^ 1][e] & pieces(side, PAWN)) s.ep = e;
        }
        s.rule50 = r50; s.captured = 0; s.move = 0;
        s.key = (side == BLACK ? ZSide : 0) ^ ZCast[s.castling] ^ (s.ep >= 0 ? ZEp[s.ep & 7] : 0);
        for (int q = 0; q < 64; q++) if (board[q]) s.key ^= ZPsq[board[q]][q];
        s.checkers = attackers_to(king(side), occ()) & byColor[side ^ 1];
        compute_blockers(s);
        refresh(s, 0); refresh(s, 1);
        return true;
    }

    void copy_from(const Position& o) {
        memcpy(board, o.board, sizeof board); memcpy(byType, o.byType, sizeof byType); memcpy(byColor, o.byColor, sizeof byColor);
        side = o.side;
        int k = std::min(o.sp, o.st[o.sp].rule50 + 1);
        for (int i = 0; i <= k; i++) st[i] = o.st[o.sp - k + i];
        sp = k;
    }

    void do_move(Move m) {
        const StateInfo& o = st[sp];
        StateInfo& n = st[sp + 1];
        n.key = o.key ^ ZSide; n.castling = o.castling; n.rule50 = o.rule50 + 1; n.move = m; n.captured = 0;
        n.attackMapValid = false;
        if (o.ep >= 0) n.key ^= ZEp[o.ep & 7];
        n.ep = -1;
        int us = side, them = us ^ 1, f = mfrom(m), t = mto(m), ty = mtype(m), pc = board[f];
        int rem[2][2], add[2][2], nr = 0, na = 0;  // {piece, sq}
        if (ty == CASTLE) {
            int rf = t > f ? t + 1 : t - 2, rt = t > f ? t - 1 : t + 1, rook = board[rf];
            move_piece(f, t); move_piece(rf, rt);
            n.key ^= ZPsq[pc][f] ^ ZPsq[pc][t] ^ ZPsq[rook][rf] ^ ZPsq[rook][rt];
            rem[nr][0] = rook; rem[nr++][1] = rf; add[na][0] = rook; add[na++][1] = rt;
        }
        else {
            int cap = board[t];
            if (ty == EP) { int cs = t + (us == WHITE ? -8 : 8); cap = board[cs]; remove(cs); n.key ^= ZPsq[cap][cs]; rem[nr][0] = cap; rem[nr++][1] = cs; }
            else if (cap) { remove(t); n.key ^= ZPsq[cap][t]; rem[nr][0] = cap; rem[nr++][1] = t; }
            n.captured = cap;
            if (cap) n.rule50 = 0;
            move_piece(f, t);
            n.key ^= ZPsq[pc][f];
            if (ptype(pc) != KING) { rem[nr][0] = pc; rem[nr++][1] = f; }
            if (ty == PROMO) {
                int np = make_piece(us, mpromo(m)); remove(t); put(np, t);
                n.key ^= ZPsq[np][t]; add[na][0] = np; add[na++][1] = t;
            }
            else {
                n.key ^= ZPsq[pc][t];
                if (ptype(pc) != KING) { add[na][0] = pc; add[na++][1] = t; }
            }
            if (ptype(pc) == PAWN) {
                n.rule50 = 0;
                if (abs(t - f) == 16) { int e = (f + t) / 2; if (PawnAtt[us][e] & pieces(them, PAWN)) { n.ep = e; n.key ^= ZEp[e & 7]; } }
            }
        }
        n.castling = o.castling & CastleMask[f] & CastleMask[t];
        n.key ^= ZCast[o.castling] ^ ZCast[n.castling];
        side = them; sp++;
        n.checkers = attackers_to(king(them), occ()) & byColor[us];
        compute_blockers(n);
        if (NNUE::loaded) {
            for (int p = 0; p < 2; p++) {
                if (ptype(pc) == KING && pcolor(pc) == p) { refresh(n, p); continue; }
                memcpy(n.acc[p], o.acc[p], sizeof n.acc[p]);
                int ks = king(p);
                int remIdx[2], addIdx[2];
                for (int i = 0; i < nr; ++i)
                    remIdx[i] = NNUE::index(p, ks, rem[i][0], rem[i][1]);
                for (int i = 0; i < na; ++i)
                    addIdx[i] = NNUE::index(p, ks, add[i][0], add[i][1]);
                NNUE::update(n.acc[p], remIdx, nr, addIdx, na);
            }
        }
    }
    void undo_move() {
        const StateInfo& n = st[sp];
        Move m = n.move; int cap = n.captured;
        sp--; side ^= 1;
        int us = side, f = mfrom(m), t = mto(m), ty = mtype(m);
        if (ty == CASTLE) {
            int rf = t > f ? t + 1 : t - 2, rt = t > f ? t - 1 : t + 1;
            move_piece(t, f); move_piece(rt, rf);
        }
        else {
            if (ty == PROMO) { remove(t); put(make_piece(us, PAWN), t); }
            move_piece(t, f);
            if (cap) put(cap, ty == EP ? t + (us == WHITE ? -8 : 8) : t);
        }
    }
    void do_null() {
        const StateInfo& o = st[sp];
        StateInfo& n = st[sp + 1];
        n.key = o.key ^ ZSide ^ (o.ep >= 0 ? ZEp[o.ep & 7] : 0);
        n.castling = o.castling; n.ep = -1; n.rule50 = o.rule50 + 1; n.captured = 0; n.move = 0; n.checkers = 0; n.blockers[0] = o.blockers[0]; n.blockers[1] = o.blockers[1];
        n.attackMap[0] = o.attackMap[0]; n.attackMap[1] = o.attackMap[1]; n.attackMapValid = o.attackMapValid;
        memcpy(n.acc, o.acc, sizeof n.acc);
        side ^= 1; sp++;
    }
    void undo_null() { sp--; side ^= 1; }

    // legality of a pseudo-legal move (castling path is validated in the generator)
    void compute_blockers(StateInfo& s) const {
        for (int c = 0; c < 2; c++) {
            int ks = king(c);
            U64 snipers = ((rook_att(ks, 0) & (byType[ROOK] | byType[QUEEN])) | (bishop_att(ks, 0) & (byType[BISHOP] | byType[QUEEN]))) & byColor[c ^ 1];
            U64 o = occ() ^ snipers, b = 0;
            while (snipers) { U64 bt = Between[ks][pop_lsb(snipers)] & o; if (bt && !(bt & (bt - 1))) b |= bt; }
            s.blockers[c] = b;
        }
    }
    bool is_capture(Move m) const { return board[mto(m)] || mtype(m) == EP; }
    bool is_cap_or_promo(Move m) const { return board[mto(m)] || mtype(m) != NORMAL; }
    // fast legality for moves produced by gen() (which already handles check evasions)
    bool legal(Move m) const {
        int us = side, f = mfrom(m), t = mto(m), ty = mtype(m);
        if (ty == EP) return legal_slow(m);
        if (board[f] == make_piece(us, KING)) return ty == CASTLE || !(attackers_to(t, occ() ^ bb(f)) & byColor[us ^ 1]);
        return !(st[sp].blockers[us] & bb(f)) || (Line[f][t] & pieces(us, KING));
    }
    bool castle_ok(int us, bool ks) const {
        int c = st[sp].castling, base = us == WHITE ? 0 : 56, them = us ^ 1;
        if (us == BLACK) c >>= 2;
        if (ks) return (c & 1) && !(occ() & (bb(base + 5) | bb(base + 6))) && !attacked_by(base + 5, them) && !attacked_by(base + 6, them);
        return (c & 2) && !(occ() & (bb(base + 1) | bb(base + 2) | bb(base + 3))) && !attacked_by(base + 3, them) && !attacked_by(base + 2, them);
    }
    // is m a move gen() could have produced in this position? (used to validate TT / killer / counter moves)
    bool pseudo_legal(Move m) const {
        int us = side, f = mfrom(m), t = mto(m), ty = mtype(m), pc = board[f];
        if (!m || !pc || pcolor(pc) != us) return false;
        int pt = ptype(pc);
        if (ty != PROMO && (m >> 14)) return false;
        if (ty == CASTLE) {
            int base = us == WHITE ? 0 : 56;
            if (pt != KING || f != base + 4 || in_check()) return false;
            if (t == base + 6) return castle_ok(us, true);
            if (t == base + 2) return castle_ok(us, false);
            return false;
        }
        if (board[t] && pcolor(board[t]) == us) return false;
        int lastRank = us == WHITE ? 7 : 0, up = us == WHITE ? 8 : -8;
        if ((ty == PROMO) != (pt == PAWN && (t >> 3) == lastRank)) return false;
        if (pt == PAWN) {
            if (ty == EP) { if (t != st[sp].ep || !(PawnAtt[us][f] & bb(t))) return false; }
            else if (PawnAtt[us][f] & byColor[us ^ 1] & bb(t)) {}
            else if (t == f + up) { if (board[t]) return false; }
            else if (t == f + 2 * up && (f >> 3) == (us == WHITE ? 1 : 6)) { if (board[f + up] || board[t]) return false; }
            else return false;
        }
        else {
            if (ty != NORMAL) return false;
            U64 a = pt == KNIGHT ? KnightAtt[f] : pt == BISHOP ? bishop_att(f, occ()) : pt == ROOK ? rook_att(f, occ()) : pt == QUEEN ? (bishop_att(f, occ()) | rook_att(f, occ())) : KingAtt[f];
            if (!(a & bb(t))) return false;
        }
        U64 chk = st[sp].checkers;
        if (chk && pt != KING) {
            if (chk & (chk - 1)) return false;
            int ks = king(us), cs = lsb(chk);
            if (!((Between[ks][cs] | bb(cs)) & bb(t))) {
                if (!(ty == EP && (bb(t - up) & chk))) return false;
            }
        }
        return true;
    }
    int gen_pawns(Move* ml, int n, bool wantCaps, bool wantQuiets, U64 tgt) const;
    bool legal_slow(Move m) const {
        int us = side, them = us ^ 1, f = mfrom(m), t = mto(m), ty = mtype(m);
        int ks = king(us);
        U64 o = occ(), capbb = 0;
        if (ty == EP) { capbb = bb(t + (us == WHITE ? -8 : 8)); o ^= capbb; }
        else if (board[t]) capbb = bb(t);
        o = (o ^ bb(f)) | bb(t);
        if (f == ks) ks = t;
        U64 nc = ~capbb;
        return !(((PawnAtt[us][ks] & pieces(them, PAWN)) | (KnightAtt[ks] & pieces(them, KNIGHT)) | (bishop_att(ks, o) & (pieces(them, BISHOP) | pieces(them, QUEEN))) |
            (rook_att(ks, o) & (pieces(them, ROOK) | pieces(them, QUEEN)))) & nc) &&
            !(KingAtt[ks] & pieces(them, KING));
    }
    bool gives_check(Move m) const {
        int us = side, them = us ^ 1, f = mfrom(m), t = mto(m), ty = mtype(m);
        int ks = king(them);
        U64 kb = bb(ks), o = (occ() ^ bb(f)) | bb(t);
        if (ty == EP) o ^= bb(t + (us == WHITE ? -8 : 8));
        if (ty == CASTLE) { int rf = t > f ? t + 1 : t - 2, rt = t > f ? t - 1 : t + 1; o = (o ^ bb(rf)) | bb(rt); return (rook_att(rt, o) & kb) != 0; }
        int pt = ty == PROMO ? mpromo(m) : ptype(board[f]);
        switch (pt) {
        case PAWN: if (PawnAtt[us][t] & kb) return true; break;
        case KNIGHT: if (KnightAtt[t] & kb) return true; break;
        case BISHOP: if (bishop_att(t, o) & kb) return true; break;
        case ROOK: if (rook_att(t, o) & kb) return true; break;
        case QUEEN: if ((bishop_att(t, o) | rook_att(t, o)) & kb) return true; break;
        default: break;
        }
        U64 rq = (byType[ROOK] | byType[QUEEN]) & byColor[us] & ~bb(f), bq = (byType[BISHOP] | byType[QUEEN]) & byColor[us] & ~bb(f);
        return (rook_att(ks, o) & rq) || (bishop_att(ks, o) & bq);
    }

    // Cheap approximate post-move hash, for prefetching the resulting position's TT entry before actually making the
    // move (hides the cache-miss latency behind the rest of this node's work). Deliberately skips castling-rights and
    // en-passant updates -- those rarely change which TT cluster a key lands in, and being exactly right doesn't
    // matter for a prefetch hint, only being close enough most of the time.
    U64 key_after(Move m) const {
        int f = mfrom(m), t = mto(m), ty = mtype(m), p = board[f];
        U64 k = key() ^ ZSide ^ ZPsq[p][f];
        if (ty == EP) { int cs = t + (side == WHITE ? -8 : 8); k ^= ZPsq[board[cs]][cs]; }
        else if (board[t]) k ^= ZPsq[board[t]][t];
        int np = ty == PROMO ? make_piece(side, mpromo(m)) : p;
        return k ^ ZPsq[np][t];
    }

    bool see_ge(Move m, int threshold) const {
        if (mtype(m) != NORMAL) return 0 >= threshold;
        int f = mfrom(m), t = mto(m);
        int swap = PieceValue[ptype(board[t])] - threshold;
        if (swap < 0) return false;
        swap = PieceValue[ptype(board[f])] - swap;
        if (swap <= 0) return true;
        U64 o = occ() ^ bb(f) ^ bb(t);
        int stm = side, res = 1;
        U64 att = attackers_to(t, o), b;
        while (true) {
            stm ^= 1; att &= o;
            U64 sa = att & byColor[stm];
            if (!sa) break;
            res ^= 1;
            if ((b = sa & byType[PAWN])) { if ((swap = PieceValue[PAWN] - swap) < res) break; o ^= b & -b; att |= bishop_att(t, o) & (byType[BISHOP] | byType[QUEEN]); }
            else if ((b = sa & byType[KNIGHT])) { if ((swap = PieceValue[KNIGHT] - swap) < res) break; o ^= b & -b; }
            else if ((b = sa & byType[BISHOP])) { if ((swap = PieceValue[BISHOP] - swap) < res) break; o ^= b & -b; att |= bishop_att(t, o) & (byType[BISHOP] | byType[QUEEN]); }
            else if ((b = sa & byType[ROOK])) { if ((swap = PieceValue[ROOK] - swap) < res) break; o ^= b & -b; att |= rook_att(t, o) & (byType[ROOK] | byType[QUEEN]); }
            else if ((b = sa & byType[QUEEN])) {
                if ((swap = PieceValue[QUEEN] - swap) < res) break;
                o ^= b & -b; att |= (bishop_att(t, o) & (byType[BISHOP] | byType[QUEEN])) | (rook_att(t, o) & (byType[ROOK] | byType[QUEEN]));
            }
            else return (att & ~byColor[stm]) ? res ^ 1 : res;
        }
        return res;
    }

    int gen(Move* ml, int mode) const;
    bool is_draw(int ply) const {
        const StateInfo& s = st[sp];
        if (s.rule50 > 99) {
            if (!s.checkers) return true;
            Move tmp[256]; int n = gen(tmp, GEN_ALL);
            for (int i = 0; i < n; i++) if (legal(tmp[i])) return true;
            return false;
        }
        int end = std::min(s.rule50, sp), cnt = 0;
        for (int i = 4; i <= end; i += 2)
            if (st[sp - i].key == s.key) { if (i <= ply) return true; if (++cnt >= 2) return true; }
        return false;
    }
    int evaluate_handcrafted() const {
        // White-relative tapered evaluation. All scores use StockZero's internal
        // units (PieceValue[PAWN] == PAWN_CP), matching the NNUE/UCI scale.
        constexpr int PHASE_MAX = 256;
        constexpr int INITIAL_NPM = 16604;
        const int phase = std::clamp((npm(WHITE) + npm(BLACK)) * PHASE_MAX / INITIAL_NPM,
            0, PHASE_MAX);
        const U64 occupied = occ();
        const U64 pawns[2] = { pieces(WHITE, PAWN), pieces(BLACK, PAWN) };
        int mg = 0, eg = 0;

        auto add = [&](int color, int mgValue, int egValue) {
            const int sign = color == WHITE ? 1 : -1;
            mg += sign * mgValue;
            eg += sign * egValue;
        };
        auto center = [](int sq) {
            const int f = sq & 7, r = sq >> 3;
            return 14 - std::abs(2 * f - 7) - std::abs(2 * r - 7);
        };

        for (int color = 0; color < 2; ++color) {
            const int sign = color == WHITE ? 1 : -1;
            const int enemy = color ^ 1;
            const int ownKing = king(color);
            const int enemyKing = king(enemy);
            const int kingFile = ownKing & 7;
            const int kingRank = ownKing >> 3;

            // Material and piece-square activity.
            for (int pt = PAWN; pt <= QUEEN; ++pt) {
                U64 piecesBB = pieces(color, pt);
                while (piecesBB) {
                    const int sq = pop_lsb(piecesBB);
                    const int file = sq & 7;
                    const int rank = color == WHITE ? (sq >> 3) : 7 - (sq >> 3);
                    const int c = center(sq);
                    const int value = PieceValue[pt];
                    mg += sign * value;
                    eg += sign * value;

                    switch (pt) {
                    case PAWN:
                        add(color, rank * 3 + c, rank * 6 + c * 2);
                        break;
                    case KNIGHT:
                        add(color, c * 5 - 18, c * 4 - 12);
                        break;
                    case BISHOP:
                        add(color, c * 3 - 8, c * 3 - 6);
                        break;
                    case ROOK:
                        add(color, (rank == 6 ? 18 : 0) + (rank >= 4 ? 4 : 0),
                            (rank == 6 ? 12 : 0) + rank * 2);
                        break;
                    case QUEEN:
                        add(color, c * 1 - 4, c * 2 - 8);
                        break;
                    }
                }
            }

            // Pawn structure: doubled, isolated, connected and passed pawns.
            int pawnsOnFile[8] = {};
            for (int f = 0; f < 8; ++f)
                pawnsOnFile[f] = popcount(pawns[color] & (0x0101010101010101ULL << f));

            for (int f = 0; f < 8; ++f) {
                if (pawnsOnFile[f] > 1)
                    add(color, -13 * (pawnsOnFile[f] - 1), -19 * (pawnsOnFile[f] - 1));
            }

            U64 ownPawns = pawns[color];
            while (ownPawns) {
                const int sq = pop_lsb(ownPawns);
                const int file = sq & 7;
                const int rank = color == WHITE ? (sq >> 3) : 7 - (sq >> 3);
                const U64 adjacentFiles =
                    (file > 0 ? (0x0101010101010101ULL << (file - 1)) : 0) |
                    (file < 7 ? (0x0101010101010101ULL << (file + 1)) : 0);

                if (!(pawns[color] & adjacentFiles))
                    add(color, -13, -18);

                if (PawnAtt[enemy][sq] & pawns[color])
                    add(color, 7, 10);

                bool passed = true;
                U64 enemyPawns = pawns[enemy] & (adjacentFiles | (0x0101010101010101ULL << file));
                while (enemyPawns) {
                    const int esq = pop_lsb(enemyPawns);
                    const int erank = esq >> 3;
                    const int srank = sq >> 3;
                    if ((color == WHITE && erank > srank) ||
                        (color == BLACK && erank < srank)) {
                        passed = false;
                        break;
                    }
                }
                if (passed) {
                    const int advance = rank;
                    const int bonus = 5 + advance * advance * 2;
                    const int ownDistance = std::max(std::abs(kingFile - file),
                        std::abs(kingRank - (sq >> 3)));
                    const int enemyDistance = std::max(std::abs((enemyKing & 7) - file),
                        std::abs((enemyKing >> 3) - (sq >> 3)));
                    add(color, bonus / 2,
                        bonus + (ownDistance < enemyDistance ? 8 : 0)
                            - (enemyDistance <= advance + 1 ? 6 : 0));
                }
            }

            // Minor-piece and major-piece mobility.
            int mobility = 0;
            U64 bbPieces = pieces(color, KNIGHT);
            while (bbPieces) {
                const int sq = pop_lsb(bbPieces);
                mobility += popcount(KnightAtt[sq] & ~byColor[color]);
            }
            bbPieces = pieces(color, BISHOP);
            while (bbPieces) {
                const int sq = pop_lsb(bbPieces);
                mobility += popcount(bishop_att(sq, occupied) & ~byColor[color]);
            }
            bbPieces = pieces(color, ROOK);
            while (bbPieces) {
                const int sq = pop_lsb(bbPieces);
                mobility += popcount(rook_att(sq, occupied) & ~byColor[color]);
            }
            bbPieces = pieces(color, QUEEN);
            while (bbPieces) {
                const int sq = pop_lsb(bbPieces);
                mobility += popcount((bishop_att(sq, occupied) | rook_att(sq, occupied)) & ~byColor[color]);
            }
            add(color, mobility * 2, mobility);

            // Bishop pair and rook files.
            if (popcount(pieces(color, BISHOP)) >= 2)
                add(color, 28, 36);

            U64 rooks = pieces(color, ROOK);
            while (rooks) {
                const int sq = pop_lsb(rooks);
                const U64 fileMask = 0x0101010101010101ULL << (sq & 7);
                if (!(pawns[color] & fileMask))
                    add(color, (pawns[enemy] & fileMask) ? 7 : 13,
                        (pawns[enemy] & fileMask) ? 9 : 15);
            }

            // King shelter and enemy-piece pressure around the king.
            U64 kingZone = KingAtt[ownKing] | bb(ownKing);
            const int forward = color == WHITE ? 8 : -8;
            for (int df = -1; df <= 1; ++df) {
                const int f = kingFile + df;
                const int r = kingRank + (forward > 0 ? 1 : -1);
                if (f >= 0 && f < 8 && r >= 0 && r < 8 &&
                    (pawns[color] & bb(r * 8 + f)))
                    add(color, 10, 2);
            }

            int pressure = 0;
            U64 attackers = pieces(enemy, PAWN);
            while (attackers) {
                const int sq = pop_lsb(attackers);
                pressure += popcount(PawnAtt[enemy][sq] & kingZone) * 2;
            }
            attackers = pieces(enemy, KNIGHT);
            while (attackers) {
                const int sq = pop_lsb(attackers);
                pressure += popcount(KnightAtt[sq] & kingZone) * 3;
            }
            attackers = pieces(enemy, BISHOP);
            while (attackers) {
                const int sq = pop_lsb(attackers);
                pressure += popcount(bishop_att(sq, occupied) & kingZone) * 2;
            }
            attackers = pieces(enemy, ROOK);
            while (attackers) {
                const int sq = pop_lsb(attackers);
                pressure += popcount(rook_att(sq, occupied) & kingZone) * 2;
            }
            attackers = pieces(enemy, QUEEN);
            while (attackers) {
                const int sq = pop_lsb(attackers);
                pressure += popcount((bishop_att(sq, occupied) | rook_att(sq, occupied)) & kingZone);
            }
            add(color, -std::min(pressure * 2, 100), 0);

            // Centralize the king as material disappears.
            const int kingCenter = center(ownKing);
            add(color, -kingCenter * 2, kingCenter * 5);
        }

        return (mg * phase + eg * (PHASE_MAX - phase)) / PHASE_MAX;
    }

    int evaluate() const {
        const StateInfo& s = st[sp];
        const bool hasNNUE = NNUE::loaded || nnue16_is_loaded() || nnue_sf161_is_loaded();
        int v;

        if (NNUE::loaded)
            v = NNUE::evaluate(s.acc, side);
        else if (nnue16_is_loaded())
            v = nnue16_eval(*this);
        else if (nnue_sf161_is_loaded())
            v = nnue_sf161_eval(*this);
        else
            v = evaluate_handcrafted();

        // Conservative 90/10 blend: NNUE remains the primary evaluator while
        // HCE supplies a small, interpretable positional correction. Both use
        // StockZero's PAWN_CP-based internal score units.
        if (hasNNUE) {
            const int hce = evaluate_handcrafted();
            v = (v * 9 + hce) / 10;
        }

        const int correction = correctionHistory[side][s.key & 16383].load(std::memory_order_relaxed);
        v += correction / 64;
        v = v * (200 - s.rule50) / 200;

        return std::clamp(v, -TBWIN_IN_MAX + 1, TBWIN_IN_MAX - 1);
    }
};
// SFNNv16-format net (HalfKAv2_hm + FullThreats + PP_3Wide, e.g. nn-89cb98a217f7.nnue). Needs the full Position
// definition above (it reads board/byType/byColor directly), so it's included here rather than up with the old NNUE code.
// EXPERIMENTAL: ported from Stockfish's dev-era source with no reference implementation to diff against; verified only on
// a handful of material-imbalance positions (correct sign and roughly right magnitude), not on real games. No incremental
// accumulator update yet -- it recomputes both perspectives from scratch on every call, so it is much slower than the old net.
#include "nnue16.hpp"
// Stockfish 16.1 "big" net format (nn-b1a57edbea57.nnue): simpler than v16 (one feature set, no threats/pairs), and
// unlike the v16 net above, byte-exact VERIFIED against the real file (every section boundary located directly in the
// data -- see the comment at the top of nnue_sf161.hpp). Reuses NNUE16's king-bucket/orientation tables, so it must be
// included after nnue16.hpp.
#include "nnue_sf161.hpp"
bool nnue16_is_loaded() { return NNUE16::loaded; }
int nnue16_eval(const Position& p) { return NNUE16::evaluate(p); }
bool nnue_sf161_is_loaded() { return NNUE_SF161Big.loaded || NNUE_SF161Small.loaded; }
int nnue_sf161_eval(const Position& p) { return NNUE_SF161Big.loaded ? NNUE_SF161Big.evaluate(p) : NNUE_SF161Small.evaluate(p); }

int Position::gen_pawns(Move* ml, int n, bool wantCaps, bool wantQuiets, U64 tgt) const {
    int us = side, them = us ^ 1, up = us == WHITE ? 8 : -8;
    U64 pawns = pieces(us, PAWN), empty = ~occ(), enemies = byColor[them];
    U64 on7 = pawns & rank_bb(us == WHITE ? 6 : 1), not7 = pawns & ~on7, r3 = rank_bb(us == WHITE ? 2 : 5);
    const U64 notA = ~0x0101010101010101ULL, notH = ~(0x0101010101010101ULL << 7);
    const int capL = us == WHITE ? 7 : -9, capR = us == WHITE ? 9 : -7;
    auto sh = [](U64 b, int d) { return d > 0 ? b << d : b >> (-d); };
    if (wantQuiets) {
        U64 b1 = sh(not7, up) & empty, b2 = sh(b1 & r3, up) & empty;
        b1 &= tgt; b2 &= tgt;
        while (b1) { int t = pop_lsb(b1); ml[n++] = mk(t - up, t); }
        while (b2) { int t = pop_lsb(b2); ml[n++] = mk(t - 2 * up, t); }
    }
    if (wantCaps) {
        U64 l = sh(not7 & notA, capL) & enemies & tgt, r = sh(not7 & notH, capR) & enemies & tgt;
        while (l) { int t = pop_lsb(l); ml[n++] = mk(t - capL, t); }
        while (r) { int t = pop_lsb(r); ml[n++] = mk(t - capR, t); }
    }
    if (on7) {
        U64 push = sh(on7, up) & empty & tgt, l = sh(on7 & notA, capL) & enemies & tgt, r = sh(on7 & notH, capR) & enemies & tgt;
        auto promo = [&](int f, int t) {
            if (wantCaps) ml[n++] = mk(f, t, PROMO, 3);
            if (wantQuiets) { ml[n++] = mk(f, t, PROMO, 2); ml[n++] = mk(f, t, PROMO, 1); ml[n++] = mk(f, t, PROMO, 0); }
            };
        while (push) { int t = pop_lsb(push); promo(t - up, t); }
        while (l) { int t = pop_lsb(l); promo(t - capL, t); }
        while (r) { int t = pop_lsb(r); promo(t - capR, t); }
    }
    int e = st[sp].ep;
    if (wantCaps && e >= 0 && ((tgt & bb(e)) || (tgt & bb(e - up)))) {
        U64 a = PawnAtt[them][e] & pawns;
        while (a) ml[n++] = mk(pop_lsb(a), e, EP);
    }
    return n;
}

// GEN_CAPS: captures, ep, queen promotions.  GEN_QUIETS: non-captures, castling, under-promotions.
// When in check every call returns the (complete) set of evasions.
int Position::gen(Move* ml, int mode) const {
    int n = 0, us = side, them = us ^ 1;
    U64 own = byColor[us], enemy = byColor[them], o = own | enemy;
    int ks = king(us);
    U64 chk = st[sp].checkers, tgt = ~0ULL, pt_target;
    bool wantCaps = mode != GEN_QUIETS, wantQuiets = mode != GEN_CAPS;
    if (chk) {
        U64 km = KingAtt[ks] & ~own;
        while (km) ml[n++] = mk(ks, pop_lsb(km));
        if (chk & (chk - 1)) return n;
        tgt = Between[ks][lsb(chk)] | bb(lsb(chk));
        wantCaps = wantQuiets = true;
        pt_target = tgt & ~own;
    }
    else pt_target = (wantCaps && !wantQuiets) ? enemy : (wantQuiets && !wantCaps) ? ~o : ~own;
    n = gen_pawns(ml, n, wantCaps, wantQuiets, tgt);
    auto emit = [&](int s, U64 a) { a &= pt_target; while (a) ml[n++] = mk(s, pop_lsb(a)); };
    U64 b = pieces(us, KNIGHT); while (b) { int s = pop_lsb(b); emit(s, KnightAtt[s]); }
    b = pieces(us, BISHOP); while (b) { int s = pop_lsb(b); emit(s, bishop_att(s, o)); }
    b = pieces(us, ROOK); while (b) { int s = pop_lsb(b); emit(s, rook_att(s, o)); }
    b = pieces(us, QUEEN); while (b) { int s = pop_lsb(b); emit(s, bishop_att(s, o) | rook_att(s, o)); }
    if (!chk) {
        emit(ks, KingAtt[ks]);
        if (wantQuiets) {
            int base = us == WHITE ? 0 : 56;
            if (castle_ok(us, true)) ml[n++] = mk(base + 4, base + 6, CASTLE);
            if (castle_ok(us, false)) ml[n++] = mk(base + 4, base + 2, CASTLE);
        }
    }
    return n;
}

std::string move_str(Move m) {
    if (!m) return "0000";
    std::string s;
    s += char('a' + (mfrom(m) & 7)); s += char('1' + (mfrom(m) >> 3));
    s += char('a' + (mto(m) & 7)); s += char('1' + (mto(m) >> 3));
    if (mtype(m) == PROMO) s += "nbrq"[mpromo(m) - KNIGHT];
    return s;
}
Move parse_move(const Position& p, const std::string& s) {
    Move ml[256]; int n = p.gen(ml, GEN_ALL);
    for (int i = 0; i < n; i++) if (p.legal(ml[i]) && move_str(ml[i]) == s) return ml[i];
    return 0;
}
U64 perft(Position& p, int d) {
    Move ml[256]; int n = p.gen(ml, GEN_ALL); U64 c = 0;
    for (int i = 0; i < n; i++) {
        if (!p.legal(ml[i])) continue;
        if (d == 1) { c++; continue; }
        p.do_move(ml[i]); c += perft(p, d - 1); p.undo_move();
    }
    return c;
}

// ----------------------------------------------------------------------------
//  Transposition table (lock-free, XOR-validated entries)
// ----------------------------------------------------------------------------
