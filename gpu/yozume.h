// Is there another solution (hasYozume of toki-batch)?
//
// The host's part of Session::line, walk_region and find_yozume (src/tsume) with rulef=tsume: the
// shortest mate, every position reached from the root by correct checks and longest effective replies,
// the main line among them, and at its positions whether a wrong check mates too. It only decides what
// to ask. The questions are small, independent of each other and go to the card (length.h, search.h).
// They are looked at in waves, so the outcome does not depend on the order of the answers.
#pragma once
#include "length.h"
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

struct Yozume {
    enum State { No = 0, Yes = 1, Open = 2 };
    struct Ask { int id, kind, turn, lo, hi; Bd b; u32 nodes; };   // kind, lo, hi: as in length.h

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

    // lengths: limit of a question about the length. budgets: of a question whether a wrong check mates,
    // one round after the other. most: questions for one figure. other: look for other solutions, too.
    Yozume(Moves& m, const Bd& root, u32 lengths, std::vector<u32> budgets, int most, bool other)
        : M(m), lengths(lengths), budgets(std::move(budgets)), most(most), other(other) {
        phase = Root; ask(KLength, root, Atk, 1, MaxLen, lengths); this->root = root;
    }
    std::vector<Ask> asks;    // to be answered; the caller takes them away
    int questions = 0;
    int length = -1;          // plies of the shortest mate, -1 if not known
    bool done() const { return over; }
    int state() const { return result; }

    // result: RMate, RNoMate or anything else for undecided. len: the length found.
    void answer(int id, int r, int len) {
        got[id] = r == RMate ? 1 : r == RNoMate ? 0 : 2;
        if (phase == Root) length = r == RMate ? len : -1;
        if (--waiting) return;
        if (questions > most) { finish(Open); return; }
        step();
    }

private:
    enum Phase { Root, Walk, Blocks, Wrong };
    struct Edge { u32 move; int to; };
    struct Node { Bd b; int side, plies; bool amari = false, clean = false, main = false; std::vector<Edge> edges; std::vector<u32> moves; std::vector<int> asked; };
    struct Item { int node; u32 move; Bd b; int id; };

    Moves& M; u32 lengths; std::vector<u32> budgets; int most; bool other;
    Bd root; Phase phase; bool over = false; int result = Open, waiting = 0;
    std::vector<signed char> got;
    std::vector<Node> node; size_t from = 0, to = 0;      // the nodes of this wave
    std::map<std::tuple<u64, u32, u32, int>, int> known;
    std::vector<Item> left; size_t round = 0; bool drops = false;

    void finish(int s) { result = s; over = true; asks.clear(); }
    Bd after(Bd b, int side, u32 m) const { play(M.T, b, side, m); return b; }
    int ask(int kind, const Bd& b, int turn, int lo, int hi, u32 nodes) {
        const int id = (int)got.size();
        got.push_back(2); ++waiting; ++questions;
        asks.push_back({id, kind, turn, lo, hi, b, nodes});
        return id;
    }
    int enter(const Bd& b, int side, int plies) {
        const auto key = std::make_tuple(side == Atk ? b.key : b.key ^ SideKey, b.hand[Atk], b.hand[Def], plies);
        const auto it = known.find(key);
        if (it != known.end()) return it->second;
        const int n = (int)node.size();
        known[key] = n; node.emplace_back(); node[n].b = b; node[n].side = side; node[n].plies = plies;
        return n;
    }

    // Goes on until there is something to ask.
    void step() {
        while (!over && !waiting) {
            if (phase == Root) {
                if (length < 0) { finish(Open); return; }
                if (!other) { finish(No); return; }
                enter(root, Atk, length); from = 0; to = 1;
                open(); phase = Walk;
            } else if (phase == Walk) { if (!settle()) return; phase = Blocks; }
            else if (phase == Blocks) {
                if (!close()) return;
                from = to; to = node.size();
                if (from == to) { judge(); phase = Wrong; } else { open(); phase = Walk; }
            } else rest();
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
        // First what is known already.
        for (const Node& n : node) if (counts(n) && n.edges.size() > 1) {
            const int t = tie(n);
            if (t == Flaw) { finish(Yes); return; }
            drops |= t == Drops;
        }
        std::map<std::tuple<u64, u32>, char> seen;
        for (size_t i = 0; i < node.size(); ++i) {
            const Node& n = node[i];
            if (!counts(n) || n.plies < 3) continue;
            for (u32 m : n.moves.empty() ? M.list(n.b, Atk) : n.moves) {
                bool correct = false;
                for (const Edge& x : n.edges) correct |= x.move == m;
                if (correct) continue;
                const Bd c = after(n.b, Atk, m);
                if (seen.emplace(std::make_tuple(c.key, c.hand[Atk]), 1).second) left.push_back({(int)i, m, c, -1});
            }
        }
        for (Item& x : left) x.id = ask(KProve, x.b, Def, 0, 0, budgets[0]);
    }
    // Every wrong check gets a few nodes, and those left open get more in the next round.
    void rest() {
        std::vector<Item> open;
        for (const Item& x : left) {
            if (got[x.id] == 1) { finish(Yes); return; }
            if (got[x.id] == 2) open.push_back(x);
        }
        left = std::move(open);
        if (left.empty() || ++round >= budgets.size()) { finish(left.empty() && !drops ? No : Open); return; }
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
};
