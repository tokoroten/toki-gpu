// Is there another solution (hasYozume of toki-batch)?
//
// The host's part of Session::line, walk_region and find_yozume (src/tsume) with rulef=tsume: the
// shortest mate, every position reached from the root by correct checks and longest effective replies,
// the main line among them, and at its positions whether a wrong check mates too. It only decides what
// to ask. The questions are small, independent of each other and go to the card (length.h, search.h).
// They are looked at in waves, so the outcome does not depend on the order of the answers.
// The questions of a wave are answered in their order, those about lengths with one table for the whole
// figure: most positions come back in the next wave.
//
// The same positions tell whether the attacker keeps a piece. The men which take no part (find_idle in
// flaws.cpp, src/idle.cpp) mostly follow from them, too, and from more questions of the same kinds.
#pragma once
#include "length.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

struct Yozume {
    enum State { No = 0, Yes = 1, Open = 2 };
    // What becomes of the questions behind one in the same wave: they are all answered, none is once one is
    // left open, or none is once there is a mate.
    enum Policy { Every = 1, UntilOpen = 2, UntilMate = 3 };
    struct Ask { int id, kind, turn, lo, hi; Bd b; u32 nodes; int policy; };   // kind, lo, hi: as in length.h

    // What the lanes of the card use to list moves, for one thread of the host.
    struct Moves {
        const Tables& T; std::unique_ptr<Hot> h; std::unique_ptr<Slow> g; Search<One> s;
        explicit Moves(const Tables& t) : T(t), h(new Hot()), g(new Slow()), s(t, *h, *g, nullptr, nullptr, 0, One()) {}
        std::vector<u32> list(const Bd& b, int side) {
            h->b = b; h->pawnMate = 0;
            u32 need; B3 ctl;
            const int n = side == Atk ? s.checks(0) : s.evasions(0, need, ctl);
            std::vector<u32> v(g->k.mv, g->k.mv + n);
            if (side == Def) std::stable_partition(v.begin(), v.end(), [](u32 m) { return !mDrop(m); });
            return v;
        }
    };

    struct Want { bool region = false, yozume = false, inert = false, first = false; };   // first: stop at the first flaw
    // limit: nodes of a question. most: questions for one figure, and as many again for the idle men.
    Yozume(Moves& m, const Bd& root, u32 limit, int most, Want want) : M(m), lengths(limit), most(most), want(want) {
        for (u32 n : {300u, 3000u}) if (n < limit) budgets.push_back(n);
        budgets.push_back(limit);
        phase = Root; ask(KLength, root, Atk, 1, MaxLen, lengths); this->root = root;
    }
    std::vector<Ask> asks;    // to be answered; the caller takes them away
    int questions = 0;
    bool contradiction = false;   // two proofs disagree: an error, never an open question
    int length = -1;          // plies of the shortest mate, -1 if not known
    bool done() const { return over; }
    int state() const { return result; }
    bool known = false;                              // the positions of the shortest mates
    enum { Clean = 0, Main = 1, Final = 2 };         // a piece is left in the main line, or by another last check
    int amari = -1;                                  // -1 if not known
    bool asked = false, idleAsked = false;           // whether other solutions and idle men were looked for
    B3 idle = zero3(), idleOpen = zero3();           // squares: men proved idle, not decided

    // result: RMate, RNoMate or anything else for undecided. len: the length found.
    void answer(int id, int r, int len) {
        contradiction |= r == RContra;
        got[id] = r == RMate ? 1 : r == RNoMate ? 0 : 2; plies[id] = len;
        if (phase == Root) length = r == RMate ? len : -1;
        if (--waiting) return;
        if (contradiction) { over = true; asks.clear(); return; }
        if (questions - before > most) { if (phase < Marks) finish(Open); else whole = narrow = false; }
        step();
    }

private:
    enum Phase { Root, Walk, Blocks, Wrong, Marks, Checks, Solve, Replies, Close, Prevent };
    // Positions are told apart by all their men. The key only makes that quick.
    typedef std::array<u8, 81> Men;
    static Men all(const Bd& b) { Men m; memcpy(m.data(), b.cell, 81); return m; }
    struct Edge { u32 move; int to; };
    struct Node { Bd b; int side, plies; bool amari = false, clean = false, main = false; std::vector<Edge> edges; std::vector<u32> moves; std::vector<int> asked; };
    struct Item { int node; u32 move; Bd b; int id; };

    Moves& M; u32 lengths; std::vector<u32> budgets; int most; Want want;
    Bd root; Phase phase; bool over = false; int result = Open, waiting = 0;
    std::vector<signed char> got; std::vector<int> plies; int before = 0;
    std::vector<Node> node; size_t from = 0, to = 0;      // the nodes of this wave
    std::map<std::tuple<u64, Men, u32, u32, int>, int> places;
    std::vector<Item> left; size_t round = 0; bool drops = false;

    // The question of other solutions is settled. With nothing else to look for that is all.
    void finish(int s) {
        result = s; asks.clear();
        if (known && want.inert && !(want.first && s == Yes)) { phase = Marks; before = questions; } else over = true;
    }
    Bd after(Bd b, int side, u32 m) const { play(M.T, b, side, m); return b; }
    int ask(int kind, const Bd& b, int turn, int lo, int hi, u32 nodes) {
        const int id = (int)got.size();
        got.push_back(2); plies.push_back(0); ++waiting; ++questions;
        asks.push_back({id, kind, turn, lo, hi, b, nodes, phase < Wrong ? UntilOpen : phase == Wrong ? UntilMate : Every});
        return id;
    }
    int enter(const Bd& b, int side, int plies) {
        const auto key = std::make_tuple(side == Atk ? b.key : b.key ^ SideKey, all(b), b.hand[Atk], b.hand[Def], plies);
        const auto it = places.find(key);
        if (it != places.end()) return it->second;
        const int n = (int)node.size();
        places[key] = n; node.emplace_back(); node[n].b = b; node[n].side = side; node[n].plies = plies;
        return n;
    }

    // Goes on until there is something to ask.
    void step() {
        while (!over && !waiting) {
            if (phase == Root) {
                if (length < 0) { finish(Open); return; }
                if (!want.region) { finish(No); return; }
                enter(root, Atk, length); from = 0; to = 1;
                open(); phase = Walk;
            } else if (phase == Walk) { if (!settle()) return; phase = Blocks; }
            else if (phase == Blocks) {
                if (!close()) return;
                from = to; to = node.size();
                if (from == to) judge(); else { open(); phase = Walk; }
            } else if (phase == Wrong) rest();
            else idleMen();
        }
    }
    // One side of each equality is known from the length of the node: which checks keep it, and which
    // replies last that long?
    void open() {
        for (size_t i = from; i < to; ++i) {
            Node& a = node[i];
            if (!a.plies) continue;
            const Bd b = a.b; const int side = a.side, plies = a.plies;
            a.moves = M.list(b, side);
            a.asked.assign(a.moves.size(), -1);
            if (a.moves.size() == 1) { a.asked[0] = -2; continue; }        // -2: correct
            for (size_t k = 0; k < a.moves.size(); ++k) {
                const Bd c = after(b, side, a.moves[k]);
                int& id = node[i].asked[k];
                if (side == Atk) {
                    const std::vector<u32> r = M.list(c, Def);
                    if (r.empty()) id = -2;
                    else if (plies > 1 || mDrop(r[0])) id = ask(KLength, c, Def, plies - 1, plies - 1, lengths);
                } else if (plies < 4) id = -2;
                else id = ask(KLength, c, Atk, plies - 3, plies - 3, lengths);
            }
        }
    }
    bool settle() {
        for (size_t i = from; i < to; ++i) {
            const int side = node[i].side; const Bd b = node[i].b;
            std::vector<std::pair<int, int>> squares;
            for (size_t k = 0; k < node[i].moves.size(); ++k) {
                int& id = node[i].asked[k]; const u32 m = node[i].moves[k];
                if (id >= 0) {
                    if (got[id] == 2) { finish(Open); return false; }
                    id = (got[id] == 1) == (side == Atk) ? -2 : -1;
                }
                if (id == -2 && side == Def && mDrop(m) && node[i].moves.size() > 1) {   // unless it is futile
                    int q = -1;
                    for (auto& x : squares) if (x.first == mTo(m)) q = x.second;
                    if (q < 0) squares.push_back({mTo(m), q = ask(KUseless, b, Def, mTo(m), node[i].plies, lengths)});
                    node[i].asked[k] = q;
                }
            }
        }
        return true;
    }
    bool close() {
        for (size_t i = from; i < to; ++i) {
            const int side = node[i].side, plies = node[i].plies; const Bd b = node[i].b;
            std::vector<Edge> e;
            for (size_t k = 0; k < node[i].moves.size(); ++k) {
                const int id = node[i].asked[k];
                if (id >= 0 && got[id] == 2) { finish(Open); return false; }
                if (id == -2 || (id >= 0 && got[id] == 0)) { const int n = enter(after(b, side, node[i].moves[k]), side ^ 1, plies - 1); e.push_back({node[i].moves[k], n}); }
            }
            if (plies && e.empty()) { finish(Open); return false; }
            node[i].edges = std::move(e);
        }
        return true;
    }

    // An equally long defence that leaves the attacker a piece is only a variation, unless all do.
    bool candidate(const Node& n, const Edge& x) const { return n.side == Atk || n.amari || !node[x.to].amari; }
    void judge() {
        // Waves are in order of the length.
        for (size_t i = node.size(); i-- > 0;) {
            Node& n = node[i];
            if (n.edges.empty()) { n.amari = n.b.hand[Atk] != 0; n.clean = !n.amari; continue; }
            const bool all = n.side == Def;
            n.amari = all;
            for (const Edge& x : n.edges) if (node[x.to].amari != all) n.amari = !all;
            n.clean = all;
            for (const Edge& x : n.edges) if (candidate(n, x) && node[x.to].clean != all) n.clean = !all;
        }
        node[0].main = true;
        for (size_t i = 0; i < node.size(); ++i) if (node[i].main) for (const Edge& x : node[i].edges) if (candidate(node[i], x)) node[x.to].main = true;
        known = true;
        amari = node[0].clean ? Clean : Main;
        if (!amari && node[0].plies >= 3) for (const Node& n : node) if (n.main && n.side == Atk && n.plies == 1 && n.edges.size() > 1)
            for (const Edge& x : n.edges) if (node[x.to].b.hand[Atk]) amari = Final;
        if (want.first && amari) { over = true; return; }
        phase = Wrong;
        if (!want.yozume) { finish(Open); return; }
        asked = true;
        // First what is known already.
        for (const Node& n : node) if (counts(n) && n.edges.size() > 1) {
            const int t = tie(n);
            if (t == Flaw) { finish(Yes); return; }
            drops |= t == Drops;
        }
        std::map<std::tuple<u64, Men, u32>, char> seen;
        for (size_t i = 0; i < node.size(); ++i) {
            const Node& n = node[i];
            if (!counts(n) || n.plies < 3) continue;
            for (u32 m : n.moves.empty() ? M.list(n.b, Atk) : n.moves) {
                bool correct = false;
                for (const Edge& x : n.edges) correct |= x.move == m;
                if (correct) continue;
                const Bd c = after(n.b, Atk, m);
                if (seen.emplace(std::make_tuple(c.key, all(c), c.hand[Atk]), 1).second) left.push_back({(int)i, m, c, -1});
            }
        }
        for (Item& x : left) x.id = ask(KProve, x.b, Def, 0, 0, budgets[0]);
    }
    // Every wrong check gets a few nodes, and those left open more in the next round.
    void rest() {
        std::vector<Item> next;
        for (Item& x : left) { if (got[x.id] == 1) { finish(Yes); return; } if (got[x.id] == 2) next.push_back(x); }
        left.swap(next);
        if (left.empty()) { finish(drops ? Open : No); return; }
        if (++round == budgets.size()) { finish(Open); return; }
        for (Item& x : left) x.id = ask(KProve, x.b, Def, 0, 0, budgets[round]);
    }

    // ---- src/tsume/flaws.cpp: several checks are correct. Do they count as one move?
    enum { Excused, Flaw, Drops };
    bool counts(const Node& n) const { return n.main && n.side == Atk && (n.plies >= 3 || node[0].plies == 1); }
    static int sign(int v) { return (v > 0) - (v < 0); }
    int tie(const Node& n) const {
        const auto& x = n.edges; const u32 a = x[0].move;
        bool drop = true, man = !mDrop(a);
        for (const Edge& e : x) { drop &= mDrop(e.move) && mBefore(e.move) == mBefore(a); man &= !mDrop(e.move) && mFrom(e.move) == mFrom(a); }
        if (n.plies == 1) return drop || man ? Excused : Flaw;
        if (drop) {
            const int p = mBefore(a), k = n.b.king;
            if (p != Lance && p != Bishop && p != Rook) return Flaw;
            for (const Edge& e : x) if (sign(mTo(e.move) % 9 - k % 9) != sign(mTo(a) % 9 - k % 9) || sign(mTo(e.move) / 9 - k / 9) != sign(mTo(a) / 9 - k / 9)) return Flaw;
            return Drops;
        }
        if (x.size() != 2 || !man || mTo(a) != mTo(x[1].move)) return Flaw;
        // Promoted or not, the same replies must take the piece at once.
        std::vector<u32> r[2];
        for (int i : {0, 1}) {
            const Node& c = node[x[i].to];
            for (const Edge& d : c.edges) if (candidate(c, d)) {
                if (mDrop(d.move) || mTo(d.move) != mTo(a)) return Flaw;
                r[i].push_back(d.move & 32767);
            }
            std::sort(r[i].begin(), r[i].end());
        }
        return !r[0].empty() && r[0] == r[1] ? Excused : Flaw;
    }

    // ---- src/idle.cpp. A man takes part if in the solution (a) it moves, captures or is captured, (b) it
    // guards the king's square or one next to it, or belongs to the defender and stands there, (c) it is
    // all that keeps a line piece from such a square, (d) a reply by which a wrong check fails moves or
    // captures it, or (e) without it a check that is illegal now gives a mate.
    // A man that has not moved still stands where it began, so squares are enough.
    struct Place { Bd b; int side, left; std::vector<u32> moves; std::vector<int> ids; };
    struct Reply { Bd b; int limit, id; B3 men; };                    // (d)
    struct Removal { Bd b; int man, limit, id, state; };              // (e). state: 0 new, 1 mate at all?, 2 in time?, 3 done
    B3 still = zero3();
    bool whole = true, narrow = true, solved = false;                 // whole: nothing undecided, narrow: few questions so far
    std::vector<Place> place; size_t lo = 0, hi = 0;
    std::set<std::tuple<u64, Men, u32, u32, int>> visited;
    std::vector<Reply> reply; std::vector<Removal> removal; std::vector<size_t> now; size_t at = 0, batch = 8;
    static bool isKing(const Bd& b, int s) { return (b.cell[s] & 15) == King; }
    void use(int s) { still = andn(still, sqb(s)); }
    void moved(u32 m) { if (!mDrop(m)) use(mFrom(m)); use(mTo(m)); }
    bool between(int a, int b, int s) const {
        const int d = M.T.dirOf[a][b];
        return d != 8 && a != b && a != s && s != b && M.T.dirOf[a][s] == d && M.T.dirOf[s][b] == d;
    }
    void see(const Bd& b) {
        const Tables& T = M.T;
        const B3 zone = T.step[0][4][b.king] | sqb(b.king);
        still = andn(still, b.side[Def] & zone);
        for (B3 z = zone; any(z);) { const int t = pop(z); still = andn(still, attackers(T, Now(b), t, Atk, b.occ) | attackers(T, Now(b), t, Def, b.occ)); }
        for (B3 men = b.side[Atk]; any(men);) {
            const int f = pop(men);
            for (B3 to = attacksFrom(T, Atk, b.cell[f] & 15, f, zero3()) & zone; any(to);) {
                const int t = pop(to), d = T.dirOf[f][t];
                if (d == 8) continue;
                int only = -1, n = 0;
                for (int s = f + dstep(d); s != t; s += dstep(d)) if (has(b.occ, s)) { only = s; ++n; }
                if (n == 1) use(only);
            }
        }
    }
    // The checks not in 'fine' are wrong. Which replies to them need a man that is idle so far?
    std::set<std::tuple<u64, Men, u32, u32, int, u32, u32, u32>> replied;
    void wrongChecks(const Bd& b, int plies, const std::vector<u32>& checks, const std::vector<u32>& fine) {
        for (u32 m : checks) {
            if (std::find(fine.begin(), fine.end(), m) != fine.end()) continue;
            const Bd c = after(b, Atk, m);
            for (u32 r : M.list(c, Def)) {
                if (mDrop(r)) break;
                B3 men = sqb(mFrom(r));
                if (mCap(r)) { if (mTo(r) != mTo(m)) men = men | sqb(mTo(r)); else if (!mDrop(m)) men = men | sqb(mFrom(m)); }
                men = men & still;
                if (!any(men)) continue;
                if (plies < 3) { still = andn(still, men); continue; }
                const Bd a = after(c, Def, r);
                if (replied.emplace(std::make_tuple(a.key, all(a), a.hand[Atk], a.hand[Def], plies, men.a, men.b, men.c)).second) reply.push_back({a, plies - 2, -1, men});
            }
        }
    }
    void visit(const Bd& b, int side, int plies) {
        if (!visited.emplace(std::make_tuple(side == Atk ? b.key : b.key ^ SideKey, all(b), b.hand[Atk], b.hand[Def], plies)).second) return;
        place.push_back({b, side, plies, {}, {}});
        see(b);
    }
    std::vector<u32> correct(const Place& p) const {   // or not known
        std::vector<u32> v;
        for (size_t k = 0; k < p.moves.size(); ++k) if (p.ids[k] == -2 || (p.ids[k] >= 0 && got[p.ids[k]] != 0)) v.push_back(p.moves[k]);
        return v;
    }
    void endIdle() { over = true; asks.clear(); if (any(still)) { if (whole) idle = still; else idleOpen = still; } }

    void idleMen() {
        if (phase == Marks) {
            idleAsked = true; still = root.occ;
            for (int s = 0; s < 81; ++s) if (has(root.occ, s) && isKing(root, s)) use(s);
            for (const Node& n : node) { see(n.b); for (const Edge& x : n.edges) moved(x.move); }
            if (any(still)) for (const Node& n : node) if (n.side == Atk) {
                std::vector<u32> fine; for (const Edge& x : n.edges) fine.push_back(x.move);
                wrongChecks(n.b, n.plies, n.moves, fine);
            }
            phase = Checks;
        } else if (phase == Checks) {
            for (size_t i : now) { const Reply& r = reply[i]; if (!got[r.id]) still = andn(still, r.men); else if (got[r.id] == 2) whole = false; }
            now.clear();
            // A few at a time: the first ones settle most men.
            for (; at < reply.size() && now.size() < batch && narrow; ++at) if (any(reply[at].men & still)) {
                reply[at].id = ask(KLength, reply[at].b, Atk, reply[at].limit, reply[at].limit, lengths); now.push_back(at);
            }
            batch *= 2;
            if (!now.empty()) return;
            if (!narrow) { if (at < reply.size() || !solved) whole = false; endIdle(); return; }
            if (any(still) && !solved) { visit(root, Atk, length); lo = 0; hi = 1; phase = Solve; }
            else if (any(still)) { remove(); phase = Prevent; }
        } else if (phase == Solve) {      // every check that mates in time and every reply that is not futile
            for (size_t i = lo; i < hi; ++i) {
                if (!place[i].left) continue;
                Place& p = place[i];
                p.moves = M.list(p.b, p.side); p.ids.assign(p.moves.size(), -1);
                std::vector<std::pair<int, int>> squares;
                for (size_t k = 0; k < p.moves.size(); ++k) {
                    if (p.side == Atk) {
                        const Bd c = after(p.b, Atk, p.moves[k]); const std::vector<u32> r = M.list(c, Def);
                        if (r.empty()) p.ids[k] = -2;
                        else if (p.left > 1 || mDrop(r[0])) p.ids[k] = ask(KLength, c, Def, p.left - 1, p.left - 1, lengths);
                    } else if (!mDrop(p.moves[k])) p.ids[k] = -2;
                    else {
                        int q = -1; const int t = mTo(p.moves[k]);
                        for (auto& x : squares) if (x.first == t) q = x.second;
                        if (q < 0) squares.push_back({t, q = ask(KUseless, p.b, Def, t, p.left, lengths)});
                        p.ids[k] = q;
                    }
                }
            }
            phase = Replies;
        } else if (phase == Replies) {
            for (size_t i = lo; i < hi; ++i) for (size_t k = 0; k < place[i].moves.size(); ++k) {
                const int side = place[i].side, limit = place[i].left, id = place[i].ids[k]; const u32 m = place[i].moves[k];
                const Bd b = place[i].b;
                if (id >= 0 && got[id] == 2) { whole = false; if (side == Def) place[i].ids[k] = -1; continue; }
                const bool in = id == -2 || (id >= 0 && got[id] == (side == Atk));
                if (!in) { if (side == Def) place[i].ids[k] = -1; continue; }
                moved(m);
                if (side == Atk) visit(after(b, side, m), Def, limit - 1);
                else place[i].ids[k] = narrow ? ask(KLength, after(b, side, m), Atk, 1, limit - 1, lengths) : -1;
            }
            phase = Close;
        } else if (phase == Close) {
            for (size_t i = lo; i < hi; ++i) if (place[i].side == Def) for (size_t k = 0; k < place[i].moves.size(); ++k) {
                const int id = place[i].ids[k]; const Bd b = place[i].b; const u32 m = place[i].moves[k];
                if (id < 0) continue;
                if (got[id] == 1) visit(after(b, Def, m), Atk, plies[id]); else whole = false;
            }
            lo = hi; hi = place.size();
            if (lo < hi && any(still) && narrow) phase = Solve;
            else {
                if (lo < hi && !narrow) whole = false;
                solved = true; batch = 8;
                if (any(still)) for (const Place& p : place) if (p.side == Atk && !p.moves.empty()) wrongChecks(p.b, p.left, p.moves, correct(p));
                phase = Checks;
            }
        } else {                            // Prevent
            for (size_t i : now) {
                Removal& r = removal[i];
                if (got[r.id] == 0) r.state = 3;
                else if (got[r.id] == 2) { r.state = 3; idleOpen = idleOpen | sqb(r.man); }
                else if (r.state == 2) { r.state = 3; use(r.man); }
            }
            const std::vector<size_t> last = std::move(now); now.clear();
            for (size_t i : last) { Removal& r = removal[i]; if (r.state == 1 && has(still, r.man)) { r.state = 2; r.id = ask(KLength, r.b, Def, r.limit, r.limit, lengths); now.push_back(i); } }
            for (; at < removal.size() && now.size() < batch && narrow; ++at) if (has(still, removal[at].man)) {
                removal[at].state = 1; removal[at].id = ask(KProve, removal[at].b, Def, 0, 0, lengths); now.push_back(at);
            }
            batch *= 2;
            if (!now.empty()) return;
            if (at < removal.size()) whole = false;
            const B3 doubt = whole ? idleOpen & still : still;
            idleOpen = doubt; idle = andn(still, doubt); over = true; asks.clear();
            return;
        }
        if (!waiting && !any(still)) endIdle();
    }
    // (e): the man goes to the defender's hand.
    void remove() {
        at = 0; batch = 8;
        std::set<std::tuple<u64, Men, u32, u32, int, int>> seen;
        const int cap = std::max(45, length);
        for (const Place& p : place) if (p.side == Atk && !p.moves.empty())
            for (B3 men = still; any(men);) {
                const int sq = pop(men), v = p.b.cell[sq], side = v >> 4;
                Bd w = p.b;
                toggle(M.T, w, side, v & 15, sq); w.cell[sq] = 0; w.hand[Def] += hunit(raw(v & 15));
                if (any(attackers(M.T, Now(w), w.king, Atk, w.occ))) continue;
                for (u32 m : M.list(w, Atk)) {
                    bool same = false; for (u32 x : p.moves) same |= (x & 32767) == (m & 32767);
                    if (same) continue;
                    const bool illegal = mTo(m) == sq ? mDrop(m) || side == Atk : mDrop(m) ? mBefore(m) == Pawn : between(mFrom(m), mTo(m), sq);
                    if (!illegal) continue;
                    const Bd c = after(w, Atk, m); const int limit = cap - (length - p.left) - 1;
                    if (seen.emplace(std::make_tuple(c.key, all(c), c.hand[Atk], c.hand[Def], limit, sq)).second) removal.push_back({c, sq, limit, -1, 0});
                }
            }
    }
};
