// Is there another solution (hasYozume of toki-batch), asked with nothing but "is it mate?".
//
// Toki finds the shortest mate first and then asks at every node of the main line whether a wrong check
// mates too. Here nobody knows the shortest mate. So this follows the checks that are the only ones to
// mate, looks at every reply, and keeps bounds of the length: a reply that is certainly shorter than
// another one is not in the main line. What can be said for every line that may be the main one is
// certain; anything else is "open" and needs toki-batch. It runs on the host and hands out questions.
#pragma once
#include "search.h"
#include <map>
#include <memory>
#include <tuple>
#include <vector>

struct Yozume {
    enum State { No = 0, Yes = 1, Open = 2 };
    struct Ask { int id; Bd b; u32 nodes; };     // the defender is to move in b
    static const int Far = 1 << 20;

    // What the lanes of the card use to list moves, for one thread of the host.
    struct Moves {
        const Tables& T; std::unique_ptr<Hot> h; std::unique_ptr<Slow> g; Search<One> s;
        explicit Moves(const Tables& t) : T(t), h(new Hot()), g(new Slow()), s(t, *h, *g, nullptr, nullptr, 0, One()) {}
        std::vector<u32> list(const Bd& b, int side) {
            h->b = b; h->pawnMate = 0;
            u32 need; B3 ctl;
            const int n = side == Atk ? s.checks(0) : s.evasions(0, need, ctl);
            return std::vector<u32>(g->k.mv, g->k.mv + n);
        }
    };

    // budgets: of a question, one round after the other. most: questions for one figure.
    Yozume(Moves& m, const Bd& root, std::vector<u32> budgets, int most) : M(m), budgets(std::move(budgets)), most(most) { attack(root); }

    std::vector<Ask> asks;    // to be answered; the caller takes them away
    int questions = 0;
    bool done() const { return over; }
    int state() const { return result; }

    // result: RMate, RNoMate or anything else for undecided. The answers may come in any order: they are
    // looked at when all of them are there, so the outcome does not depend on it.
    void answer(int id, int r) {
        checks[id].result = r == RMate ? 1 : r == RNoMate ? 0 : 2;
        if (--waiting) return;
        std::vector<int> now; now.swap(asked);
        for (int n : now) round(n);
        memo.assign(node.size(), Value()); known.assign(node.size(), 0);
        if (value(0).state != Open) { result = memo[0].state; over = true; }   // no need to go on
        start();
    }
    // After the constructor: a figure with nothing to ask is judged at once.
    void start() {
        while (!over && !waiting) {
            std::vector<int> now; now.swap(todo);
            for (int n : now) ask(n);
            if (!waiting && todo.empty()) judge();
        }
    }

private:
    struct Check { int node; u32 move; signed char result; bool quiet; };   // result: 1 mate, 0 no mate, 2 undecided, -1 not asked
    struct Reply { int node; bool between; };
    struct Node {                      // the attacker is to move, and it is mate
        Bd b; int from, count;         // its checks
        int round = 0;
        bool one = false;              // mate in one
        bool closed = false;           // everything is known
        bool open = false;             // some check is undecided
        int only = -1;                 // the only check that mates
        int mates = 0;
        bool flaw = false, twins = false, quick = false;
        std::vector<Reply> replies;    // after the only check
    };
    struct Value { int lo, hi, state; };

    Moves& M; std::vector<u32> budgets; int most;
    std::vector<Node> node; std::vector<Check> checks; std::vector<int> todo, asked;   // nodes to ask about, nodes asked about
    int waiting = 0;
    std::map<std::tuple<u64, u32, u32>, int> seen;
    bool over = false, full = false; int result = Open;

    static bool same(const Bd& a, const Bd& b) { return !memcmp(a.cell, b.cell, sizeof a.cell) && a.hand[0] == b.hand[0] && a.hand[1] == b.hand[1]; }
    Bd after(Bd b, int side, u32 m) const { play(M.T, b, side, m); return b; }
    int attack(const Bd b) {
        const auto key = std::make_tuple(b.key, b.hand[Atk], b.hand[Def]);
        const auto it = seen.find(key);
        if (it != seen.end() && same(node[it->second].b, b)) return it->second;
        const int n = (int)node.size();
        seen[key] = n;
        node.emplace_back();
        Node& a = node.back();
        a.b = b; a.from = (int)checks.size();
        for (u32 m : M.list(b, Atk)) {
            Check c; c.node = n; c.move = m; c.result = -1; c.quiet = false;
            const Bd d = after(b, Atk, m);
            const std::vector<u32> r = M.list(d, Def);
            if (r.empty()) { c.result = 1; a.one = true; }
            for (u32 x : r) if (!blocks(b, m, x)) c.quiet = true;
            checks.push_back(c);
        }
        a.count = (int)checks.size() - a.from;
        if (a.one && n) a.closed = true;       // the last check: nothing counts here
        else if (a.one) last(a);
        else todo.push_back(n);
        return n;
    }
    // A reply that stands between: it may be futile, and then it does not count.
    static bool blocks(const Bd& b, u32 check, u32 reply) { return mBefore(reply) != King && mTo(reply) != mTo(check) && (mDrop(reply) || !mCap(reply)); }

    // A mate in one move: only one man may do it.
    void last(Node& a) {
        a.closed = true;
        std::vector<u32> m;
        for (int i = 0; i < a.count; ++i) {
            const Check& c = checks[a.from + i];
            if (c.result == 1) m.push_back(c.move);
            else if (!c.quiet) a.open = true;   // mate too if the replies are all futile
        }
        for (u32 x : m) if (mDrop(x) != mDrop(m[0]) || mFrom(x) != mFrom(m[0])) a.flaw = true;
    }
    void ask(int n) {
        Node& a = node[n];
        if (questions + a.count > most) { full = a.closed = a.open = true; return; }
        a.closed = false;
        bool any = false;
        for (int i = 0; i < a.count; ++i) {
            Check& c = checks[a.from + i];
            if (c.result == 0 || c.result == 1) continue;
            asks.push_back({a.from + i, after(a.b, Atk, c.move), budgets[a.round]});
            ++questions; any = true; ++waiting;
        }
        if (any) asked.push_back(n); else round(n);
    }
    static int sign(int v) { return (v > 0) - (v < 0); }
    // The mating checks may be one move for the rules: promoted or not, or a line piece dropped from
    // further away. That takes the lengths, so it is not decided here.
    bool twin(const Node& a, const std::vector<u32>& m) const {
        const u32 x = m[0];
        if (m.size() == 2 && !mDrop(x) && !mDrop(m[1]) && mFrom(x) == mFrom(m[1]) && mTo(x) == mTo(m[1])) return true;
        const int k = a.b.king, p = mBefore(x);
        if (!mDrop(x) || (p != Lance && p != Bishop && p != Rook)) return false;
        for (u32 y : m) if (!mDrop(y) || mBefore(y) != p || sign(mTo(y) % 9 - k % 9) != sign(mTo(x) % 9 - k % 9) || sign(mTo(y) / 9 - k / 9) != sign(mTo(x) / 9 - k / 9)) return false;
        return true;
    }
    // All answers of a round are there.
    void round(int n) {
        Node& a = node[n];
        std::vector<u32> m; int left = 0;
        bool quick = false;     // some mating check might be the last one, all replies being futile
        for (int i = 0; i < a.count; ++i) {
            const Check& c = checks[a.from + i];
            if (c.result == 1) { m.push_back(c.move); a.only = a.from + i; quick |= !c.quiet; } else if (c.result) ++left, quick |= !c.quiet;
        }
        a.mates = (int)m.size(); a.quick = quick;
        a.flaw = m.size() > 1 && !twin(a, m);
        a.closed = true; a.open = left > 0; a.twins = m.size() > 1 && !a.flaw;
        if (m.size() != 1) { a.only = -1; return; }
        if (!a.replies.empty()) return;
        const Check c = checks[a.only];
        std::vector<Reply> r;
        const Bd before = node[n].b, d = after(before, Atk, c.move);
        for (u32 x : M.list(d, Def)) r.push_back({attack(after(d, Def, x)), blocks(before, c.move, x)});
        node[n].replies = std::move(r);
    }

    // ---- what is certain so far
    std::vector<Value> memo; std::vector<char> known;
    Value value(int n) {
        if (known[n]) return memo[n];
        const Node& a = node[n];
        Value v{1, Far, Open};
        if (a.one) v = {1, 1, n ? No : a.flaw ? Yes : a.open ? Open : No};
        else if (a.closed && a.mates) {
            v.lo = a.quick ? 1 : 3;
            if (a.flaw) v.state = v.lo >= 3 ? Yes : Open;
            else if (!a.twins) {
                int lo = 0, hi = 0; bool real = false;
                std::vector<Value> r;
                for (const Reply& x : a.replies) {
                    r.push_back(value(x.node));
                    if (!x.between) { real = true; lo = lo > r.back().lo ? lo : r.back().lo; }
                    hi = hi > r.back().hi ? hi : r.back().hi;
                }
                int no = 0, yes = 0, may = 0;
                for (size_t i = 0; i < r.size(); ++i) if (r[i].hi >= lo) { ++may; no += r[i].state == No; yes += r[i].state == Yes; }
                v.lo = real ? lo + 2 : 1; v.hi = mn(Far, hi + 2);
                v.state = no == may ? No : yes == may && real ? Yes : Open;
                // If an undecided check mates too, that is another solution by itself. So only a "no" is lost.
                if (a.open) { v.lo = mn(v.lo, a.quick ? 1 : 3); if (v.state == No || v.lo < 3) v.state = Open; }
            }
        }
        known[n] = 1; memo[n] = v;
        return v;
    }
    // Undecided checks that matter for the result get the next budget. False if there are none.
    bool more(int n, std::vector<char>& been) {
        if (been[n]) return false;
        been[n] = 1;
        Node& a = node[n];
        if (a.one || a.flaw || a.twins || value(n).state != Open) return false;
        bool any = false;
        if (a.open && a.round + 1 < (int)budgets.size()) { ++a.round; todo.push_back(n); any = true; }
        // One reply with another solution and one without, and both may be the main line: no use.
        int lo = 0, yes = 0, no = 0;
        for (const Reply& x : a.replies) if (!x.between) lo = lo > value(x.node).lo ? lo : value(x.node).lo;
        for (const Reply& x : a.replies) { const Value v = value(x.node); if (v.hi >= lo && !x.between) yes += v.state == Yes, no += v.state == No; }
        if (yes && no) return any;
        for (const Reply& x : a.replies) if (value(x.node).hi >= lo) any |= more(x.node, been);
        return any;
    }
    // Everything asked is answered.
    void judge() {
        memo.assign(node.size(), Value()); known.assign(node.size(), 0);
        result = value(0).state;
        if (result == Open && !full) {
            std::vector<char> been(node.size());
            if (more(0, been)) return;
        }
        over = true;
    }
};
