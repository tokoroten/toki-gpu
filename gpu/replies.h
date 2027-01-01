// Which reply of the defender to a check leaves no mate (the field "reply")?
//
// The question is a position with the defender in check and the reply played so far. The answer is one of:
//   k  after the reply there is no mate: it stays
//   n  there is a mate or it is open, and after the new reply there is none
//   l  there is a mate after every reply
//   o  not settled within the nodes allowed
// The new reply is the first in this order: a man on the board before a drop, the drop nearest the king,
// the fewest checks left, USI. The nodes of a question grow 1000, 30000, 900000, ... (steps=) up to the limit. The first of
// the order proven with the smallest number wins; after that only a man on the board or a nearer drop is
// still tried. Only this file decides what to ask, one position after another; each goes to the card as a
// question of its own with an empty table, so the answer does not depend on what else is on the card.
#pragma once
#include "yozume.h"

struct Replies {
    enum { Ahead = 4 };     // replies asked at once with the smallest number of nodes
    struct Ask { int id; Bd b; int turn; u32 nodes; };
    struct Move { u32 move; int tier, checks; char usi[6]; bool mates; u32 open; Bd after; };   // open: nodes that did not settle it
    struct Seen { int move; u32 nodes; int result; u32 used; };   // move: place in the list, -1 for the whole position, -2 for the old reply

    static void usi(u32 m, char* to) {
        const int t = mTo(m), f = mFrom(m);
        if (mDrop(m)) { *to++ = ".PLNSGBR"[mBefore(m)]; *to++ = '*'; }
        else { *to++ = (char)('1' + f % 9); *to++ = (char)('a' + f / 9); }
        *to++ = (char)('1' + t % 9); *to++ = (char)('a' + t / 9);
        if (mProm(m)) *to++ = '+';
        *to = 0;
    }
    // The legal reply spelled like this, 0 if there is none (no move is 0: from and to would be the same).
    static u32 find(Yozume::Moves& M, const Bd& b, const char* text) {
        char t[6];
        for (u32 m : M.list(b, Def)) { usi(m, t); if (!strcmp(t, text)) return m; }
        return 0;
    }
    // steps=: numbers of nodes tried before the limit of the question
    static std::vector<u32>& ladder() { static std::vector<u32> v = {1000, 30000, 900000, 27000000}; return v; }
    static std::vector<u32> budgets(u32 limit) {
        std::vector<u32> v;
        for (u32 n : ladder()) if (n < limit) v.push_back(n);
        v.push_back(limit);
        return v;
    }

    // The old reply would be asked with each number of nodes in turn. It is asked with the last one at once:
    // the nodes used tell which one would have been enough, since the limit only says where a search stops.
    static u32 enough(u32 limit, u32 used) { for (u32 n : budgets(limit)) if (used <= n) return n; return limit; }

    // result, used: of that question.
    Replies(Yozume::Moves& m, const Bd& root, u32 old, u32 limit, int result, u32 used) : M(m), root(root), old(old), steps(budgets(limit)) {
        took(result, result == RMate || result == RNoMate ? enough(limit, used) : limit, used);
    }
    std::vector<Ask> asks;  // to be answered; the caller takes them away
    std::vector<Seen> seen;
    std::vector<Move> list;
    char state = 0;         // the answer, 0 while it is not known
    u32 limit = 0;          // k, n: nodes allowed for the proof of that reply. l: the most any proof took. o: the last number
    bool redo = false;      // a question that counts ended for another reason than its nodes: more of them would not help
    const char* next() const { return state == 'n' ? list[best].usi : ""; }
    bool contradiction = false;

    unsigned long long used = 0;   // nodes of the questions that count: those behind the reply found do not
    int more = 1;           // replies asked at once with more nodes. The caller raises it when the card has room. It changes no answer.

    void answer(int id, int r, u32 n) {
        if (state || id >> 10 != round) return;   // of a round that is over
        if (phase == Whole) {
            if (saw({-1, steps[level], r, n})) return;
            if (r == RMate) { for (auto& c : list) c.mates = true; limit = steps[level]; }
            begin(); return;
        }
        got[id & 1023] = {r, n};
        go();
    }

private:
    enum { Whole, Round };
    Yozume::Moves& M; Bd root; u32 old; std::vector<u32> steps;
    int phase = Round, best = -1, round = 0; u32 proof = 0; size_t level = 0, at = 0, looked = 0; bool oldMates = false, first = true;
    std::vector<int> turn;  // what this round asks, in the order: asked up to at, looked at up to looked
    std::vector<std::pair<int, u32>> got;

    bool saw(const Seen& x) {
        seen.push_back(x); used += x.used; redo |= x.result == RDepth || x.result == RArena;
        if (x.result == RContra) { contradiction = true; state = 'o'; }
        return contradiction;
    }
    void took(int r, u32 nodes, u32 n) {
        if (saw({-2, nodes, r, n})) return;
        if (r == RNoMate) { state = 'k'; limit = nodes; return; }
        if (r == RMate) { oldMates = true; limit = nodes; }
        // Another reply is needed.
        for (u32 m : M.list(root, Def)) {
            Move c; c.move = m; c.after = root; play(M.T, c.after, Def, m); usi(m, c.usi);
            c.checks = (int)M.list(c.after, Atk).size();
            c.tier = mDrop(m) ? std::max(abs(mTo(m) / 9 - root.king / 9), abs(mTo(m) % 9 - root.king % 9)) : 0;
            c.mates = m == old && oldMates; c.open = m == old && !oldMates ? steps.back() : 0;
            list.push_back(c);
        }
        std::sort(list.begin(), list.end(), [](const Move& a, const Move& b) { return a.tier != b.tier ? a.tier < b.tier : a.checks != b.checks ? a.checks < b.checks : strcmp(a.usi, b.usi) < 0; });
        level = 0; begin();
    }
    bool triable(const Move& c) const { return !c.mates && (best < 0 || c.tier < list[best].tier); }
    // One round with steps[level].
    void begin() {
        phase = Round; turn.clear(); at = looked = 0; ++round;
        for (size_t i = 0; i < list.size(); ++i) {
            const Move& c = list[i];
            if (triable(c) && (!c.checks || c.open < steps[level])) turn.push_back((int)i);
        }
        got.assign(turn.size(), {-1, 0});
        go();
    }
    // Looks at the answers in the order, whatever order they came in, and asks what is missing.
    void go() {
        int win = -1;
        while (looked < turn.size() && win < 0) {
            const int i = turn[looked]; Move& c = list[i];
            if (!c.checks) { win = i; break; }
            if (looked == at) {
                const size_t most = level ? (size_t)more : Ahead;
                for (size_t n = 0; n < most && at < turn.size() && list[turn[at]].checks; ++n, ++at) asks.push_back({round << 10 | (int)at, list[turn[at]].after, Atk, steps[level]});
                return;
            }
            const auto& a = got[looked];
            if (a.first < 0) return;
            if (saw({i, steps[level], a.first, a.second})) return;
            ++looked;
            if (a.first == RMate) { c.mates = true; limit = mx32(limit, steps[level]); }
            else if (a.first == RNoMate) win = i;
            else c.open = steps[level];
        }
        if (win >= 0) { best = win; proof = steps[level]; }
        // The next round. Before it one question for all the replies together.
        if (!first) ++level;
        else if (steps.size() > 1) level = 1;
        first = false;
        bool any = false;
        for (const Move& c : list) any |= triable(c);
        if (level >= steps.size() || !any) { finish(); return; }
        if (best < 0) { phase = Whole; ++round; asks.push_back({round << 10, root, Def, steps[level]}); return; }
        begin();
    }
    void finish() {
        if (best >= 0) { state = list[best].move == old ? 'k' : 'n'; limit = proof; return; }
        for (const Move& c : list) if (!c.mates) { state = 'o'; limit = steps.back(); return; }
        state = 'l';
    }
};
