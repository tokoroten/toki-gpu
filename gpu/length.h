// How long is the shortest mate, under TSUME's rule on futile interpositions (rulef=tsume)?
//
// The core of Toki's search for a length: Solver::Impl::bounded, can, neutral, blocks_are_futile and
// prior_within (analysis.cpp) with the switches of rulef=tsume, where a surplus, a moving interposition
// and the recapture by the king play no part. Lengths are counted in plies. What Toki adds for long
// problems (trials without a length, replayed lines, two- to six-ply filters) is left out: it saves
// time and does not change an answer.
//
// As in search.h one warp is one search and a machine with explicit frames takes the place of recursion.
#pragma once
#include "search.h"

enum { KProve = 0, KLength = 1, KUseless = 2 };   // kinds of questions
// KLength: is there a mate within qhi plies, and how long is it? Tried from qlo upwards.
// KUseless: is an interposition on the square qlo futile where the mate takes qhi plies?
enum { LEnter = 10, LSelect, LReturn, LFutile, LNeutral, LPrior, LBool };
static const int Never = 4000, MaxLen = 400, LFrames = 1000;
static_assert(MaxLen + 2 < Never && Never < 32767, "lengths are kept in 16 bits");

struct Bound {   // 32 bytes, as Interval
    u64 key; u32 hand; short low, high; u16 best; short at; u16 effort, pad; u32 pn, dn;
};
struct LFrame {
    int kind;                 // LSelect: a node, LFutile, LNeutral or LPrior: a part of a node of the defender
    int side, limit, base, n, reg, choice, node;
    u32 thp, thd, begin, pref, hand;
    u64 key;
    int high, low, stage, mid, i, ignored, floor;
    u32 drop, take[2];
};
HD u32 linear_cost(bool atk, u32 d, u32 p) {
    const u32 w = atk ? 8 : 4, u = d + 3 * (d - mn(d, p));
    return (u + w - 1) / w;
}
HD u32 linear_bound(bool atk, u32 bound, u32 total, u32 residual, u32 d, u32 p) {
    if (bound == Inf) return Inf;
    const u32 w = atk ? 8 : 4, quota = bound - total + linear_cost(atk, d, p);
    const u64 lim = (u64)(quota - 1) * w, need = lim < p ? lim + 1 : p + (lim - p) / 4 + 1, all = (u64)residual + quota;
    return (u32)(all < need ? all : need);
}

template<class P> struct Length {
    Search<P, true>& s; const Tables& T; Hot& h; Slow& g; P par;
    HD Length(Search<P, true>& x) : s(x), T(x.T), h(x.h), g(x.g), par(x.par) {}
    static_assert(sizeof(LFrame) * (LFrames + 2) <= sizeof(u64) << 17, "frames");
    static_assert(sizeof(Bound) == 32, "bound");
    HD LFrame& fr(int i) const { return ((LFrame*)g.hints.slots)[i]; }
    HD static Val within(int n, u32 best) { Val v = vWin(0, (u32)n, best); return v; }
    HD static Val longer(int n, u32 best) { Val v = vLose(0); v.len = (u16)n; v.best = (u16)best; return v; }
    HD static u64 keyOf(const Bd& b, int side) { return side == Atk ? b.key : b.key ^ SideKey; }
    HD static int dist(int a, int b) { int x = a % 9 - b % 9, y = a / 9 - b / 9; x = x < 0 ? -x : x; y = y < 0 ? -y : y; return x > y ? x : y; }

    // ---- bounds
    HD u32 bucket(u64 key, u32 hand) const { return ((u32)key ^ (u32)(key >> 40) ^ hand * 0x9e3779b1u) & s.mask; }
    HD const Bound* find(u64 key, u32 hand) const {
        const u32 b = bucket(key, hand);
        if (!((s.live[b >> 5] >> (b & 31)) & 1)) return 0;
        const Bound* e = (const Bound*)&s.tt[b];
        for (int i = 0; i < 2; ++i) if (e[i].effort && e[i].key == key && e[i].hand == hand) return e + i;
        return 0;
    }
    // What is known about a position with this limit.
    HD Val look(u64 key, u32 hand, int side, int limit, u32 first, u32* best = 0) const {
        const int least = side == Atk ? 1 : 0;
        if (limit < least) return longer(least, 0);
        const Bound* e = find(key, hand);
        Val v = vEst(first, 1, 0);
        if (!e) return v;
        if (best) *best = e->best;
        if (e->high <= limit) return within(e->high, e->best);
        if (e->low > limit) return longer(e->low, e->best);
        if (e->at == limit && e->pn) { v = vEst(e->pn, e->dn, 0); }
        v.best = e->best;
        return v;
    }
    HD void store(u64 key, u32 hand, int limit, const Val& v, u32 work) {   // lane 0
        const u32 b = bucket(key, hand);
        Bound* e = (Bound*)&s.tt[b];
        if (!((s.live[b >> 5] >> (b & 31)) & 1)) { e[0].effort = e[1].effort = 0; s.live[b >> 5] |= 1u << (b & 31); }
        work = mn(65535u, work + 1);
        int at = -1;
        for (int i = 0; i < 2; ++i) if (e[i].effort && e[i].key == key && e[i].hand == hand) at = i;
        if (at < 0) {
            at = !e[0].effort ? 0 : !e[1].effort ? 1 : e[1].effort < e[0].effort;
            Bound& x = e[at];
            x.key = key; x.hand = hand; x.low = -1; x.high = Never; x.best = 0; x.at = -1; x.effort = 0; x.pad = 0; x.pn = x.dn = 0;
        }
        Bound& x = e[at];
        if (work > x.effort) x.effort = (u16)work;
        if (v.best) x.best = v.best;
        if (!v.pn) { if (v.len < x.high) x.high = (short)v.len; }
        else if (!v.dn) { if (v.len > x.low) x.low = (short)v.len; }
        else { x.at = (short)limit; x.pn = v.pn; x.dn = v.dn; }
        if (x.low > x.high) h.result = RContra;
    }

    // ---- frames, by lane 0
    HD bool full() { if (h.ply + 1 < LFrames) return false; h.result = RDepth; h.mode = MDone; return true; }   // one frame is kept back
    HD void push(int side, int limit, u32 thp, u32 thd) {
        if (full()) return;
        LFrame& f = fr(++h.ply);
        f.kind = LSelect; f.side = side; f.limit = limit; f.thp = thp; f.thd = thd;
        h.mode = LEnter;
    }
    HD LFrame& pushPart(int kind, int node) {
        const bool no = full();
        LFrame& f = fr(no ? LFrames : ++h.ply);   // the frame kept back is written, never read
        f.kind = kind; f.node = node; f.stage = 0;
        if (!no) h.mode = kind;
        return f;
    }
    HD void tell(bool x) { h.flag = x; h.mode = LBool; }          // a part is done
    HD void back(const Val& v) { h.ret = v; h.mode = LReturn; }   // a node is done

    // h.b, h.turn, h.budget, h.kind, h.qlo and h.qhi are set; the table is empty or about the same men.
    HD void begin() {
        if (par.lane() == 0) {
            h.nodes = 0; h.maxPly = 0; h.result = RNone; h.top = 0; h.ply = -1; h.limit = h.budget;
            const int least = h.turn == Atk ? 1 : 0;
            if (h.kind == KLength) {
                if (h.qlo < least) h.qlo = least;
                if ((h.qlo ^ least) & 1) ++h.qlo;
                if (h.qlo > h.qhi) { h.result = RNoMate; h.mode = MDone; }
                else push(h.turn, h.qlo, Inf, Inf);
            } else push(Def, h.qhi, Inf, Inf);
        }
        par.sync();
    }
    HD void stop(int why) { par.sync(); if (par.lane() == 0) { h.result = why; h.mode = MDone; } par.sync(); }

    // Drops behind the other replies; they already are in order of their distance.
    HD int partition(int base, int n) {
        int reg = 0;
        for (int c = 0; c < n; c += P::W) { const int i = c + par.lane(); reg += popc(par.ballot(i < n && !mDrop(g.k.mv[base + i]))); }
        int a = 0, d = 0;
        for (int c = 0; c < n; c += P::W) {   // through the array of hands
            const int i = c + par.lane();
            const bool in = i < n; const u32 m = in ? g.k.mv[base + i] : 0;
            const u32 board = par.ballot(in && !mDrop(m)), drop = par.ballot(in && mDrop(m)), low = (1u << par.lane()) - 1;
            if (in) g.k.hand[base + (mDrop(m) ? reg + d + popc(drop & low) : a + popc(board & low))] = m;
            a += popc(board); d += popc(drop);
        }
        par.sync();
        for (int i = par.lane(); i < n; i += P::W) g.k.mv[base + i] = g.k.hand[base + i];
        par.sync();
        return reg;
    }

    HD void enter() {
        const int ply = h.ply;
        LFrame& f = fr(ply);
        const int side = f.side, limit = f.limit, base = h.top;
        const bool atk = side == Atk, part = h.kind == KUseless && !ply;
        const u64 key = keyOf(h.b, side);
        const u32 hand = h.b.hand[Atk];
        u32 pref = 0;
        if (!part) {
            const Val v = look(key, hand, side, limit, 1, &pref);
            if (!v.pn || !v.dn) { par.sync(); if (par.lane() == 0) { f.base = -1; back(v); } par.sync(); return; }
        }
        if (h.nodes >= h.limit) { stop(RNodes); return; }
        if (ply >= LFrames - 4) { stop(RDepth); return; }
        u32 need; B3 ctl;
        const int n = atk ? s.checks(base) : s.evasions(base, need, ctl);
        if (n > MaxGen || base + n > Arena) { stop(RArena); return; }
        par.sync();
        const int reg = atk ? n : partition(base, n);
        par.sync();
        if (par.lane() == 0) {
            f.key = key; f.hand = hand; f.begin = h.nodes; f.base = base; f.n = n; f.reg = reg; f.choice = -1; f.pref = pref;
            ++h.nodes; h.top = base + n;
            h.mode = LSelect;
        }
        par.sync();
        if (part) {
            if (par.lane() == 0) {
                int i = reg;
                while (i < n && mTo(g.k.mv[base + i]) != h.qlo) ++i;
                if (i == n) { h.result = RContra; h.mode = MDone; }
                else { LFrame& q = pushPart(LFutile, ply); q.drop = g.k.mv[base + i]; q.low = reg ? 2 : 0; q.high = limit; }
            }
            par.sync();
            return;
        }
        if (!n) { if (par.lane() == 0) back(atk ? longer(Never, 0) : within(0, 0)); par.sync(); return; }
        if (!atk && reg && limit < 2) { if (par.lane() == 0) back(longer(2, g.k.mv[base] & 32767)); par.sync(); return; }
        if (atk) {
            B3 flights = zero3();
            if (n >= 4) flights = andn(andn(T.step[0][4][h.b.king], h.b.side[Def]), s.control(s.listSquares(h.b.side[Atk])));
            const int m = s.mateOne(base, n, flights);
            if (m >= 0) { par.sync(); if (par.lane() == 0) back(within(1, g.k.mv[base + m] & 32767)); par.sync(); return; }
        }
        // The children in the table. The first one that decides ends the node.
        for (int c = 0; c < n; c += P::W) {
            const int i = c + par.lane();
            bool ends = false; Val v = vEst(1, 1, 0);
            if (i < n) {
                const u32 m = g.k.mv[base + i];
                const int d = dist(mTo(m), h.b.king);
                const int ord = 10 + ((m & 32767) == pref ? 200 : 0) + (mCap(m) ? 20 : 0) + (atk ? (mProm(m) ? 4 : 0) - d : mBefore(m) == King ? 8 : 0);
                v = look(key_after(T, h.b, side, m) ^ (atk ? SideKey : 0), atk ? hand_after(h.b, Atk, m) : hand, side ^ 1, limit - 1,
                         atk && mAfter(m) != Knight && d > 1 ? d : 1);
                s.putKid(base + i, v, (u32)ord);
                ends = atk ? !v.pn : !v.dn && (i < reg || v.len >= Never);
            }
            const u32 bits = par.ballot(ends);
            if (bits) {
                par.sync();
                if (par.lane() == 0) decided(f, base + c + ctz(bits));
                par.sync();
                return;
            }
        }
        par.sync();
    }
    HD void decided(const LFrame& f, int i) {   // lane 0: this child settles the node
        const Val v = s.getKid(i); const u32 m = g.k.mv[i] & 32767;
        const int len = v.len + 1 < Never ? v.len + 1 : Never;
        back(f.side == Atk ? within(len, m) : longer(len, m));
    }

    static const u32 Gone = ~0u;      // in Kids::ord: a futile interposition
    HD void select() {
        const LFrame& f = fr(h.ply);
        const bool atk = f.side == Atk;
        const int base = f.base, n = f.n, reg = f.reg;
        Pick p; p.best = p.second = Inf; p.chosen = p.rank = 0; p.idx = ~0u; p.largest = p.sum = p.active = 0;
        for (int i = par.lane(); i < reg; i += P::W) {
            const u32 a = atk ? g.k.pn[base + i] : g.k.dn[base + i], d = atk ? g.k.dn[base + i] : g.k.pn[base + i];
            if (!d) continue;
            Pick q; q.best = a; q.second = Inf; q.chosen = g.k.ord[base + i]; q.rank = d; q.idx = i;
            q.sum = linear_cost(atk, d, a); q.largest = d - q.sum; q.active = 1;
            p = join(p, q);
        }
        if (P::W > 1) s.reduce(p, reg);
        par.sync();
        if (par.lane() == 0) rest(f, p, atk, base, n, reg);
        par.sync();
    }
    HD void rest(const LFrame& f, Pick p, bool atk, int base, int n, int reg) {   // lane 0
        if (!p.active) {
            // Everything but the interpositions by a drop is settled. These come one after the other.
            int len = atk ? Never : 0; u32 move = 0;
            for (int i = 0; i < n; ++i) {
                if (g.k.ord[base + i] == Gone) continue;
                const u32 pn = g.k.pn[base + i], dn = g.k.dn[base + i];
                if (i >= reg && pn) {
                    if (dn) { p.idx = i; p.best = dn; p.rank = pn; p.sum = linear_cost(false, pn, dn); p.largest = pn - p.sum; p.second = Inf; p.active = 1; break; }
                    // It lasts too long: is it futile?
                    fr(h.ply).choice = i;
                    LFrame& q = pushPart(LFutile, h.ply);
                    q.drop = g.k.mv[base + i]; q.low = reg ? 2 : 0; q.high = len;
                    return;
                }
                const int v = mn((int)(g.k.lb[base + i] >> 16) + 1, Never);
                if (atk ? v < len : v > len) { len = v; move = g.k.mv[base + i] & 32767; }
            }
            if (!p.active) { back(atk ? longer(len, move) : within(len, move)); return; }
        }
        const u32 total = (u32)mn((u64)(Inf - 1), (u64)p.largest + p.sum);
        const u32 thMin = atk ? f.thp : f.thd, thSum = atk ? f.thd : f.thp, m = g.k.mv[base + p.idx];
        if (p.best >= thMin || total >= thSum) {
            Val v = vEst(atk ? p.best : total, atk ? total : p.best, 0); v.best = (u16)(m & 32767);
            back(v);
            return;
        }
        u32 lo = p.second >= Inf ? Inf : p.second + (p.second >> 2) + 1, hi = linear_bound(atk, thSum, total, p.largest, p.rank, p.best);
        lo = mn(thMin, lo);
        if (f.limit <= 5) lo = hi = Inf;    // a cheap child is resolved at once
        fr(h.ply).choice = (int)p.idx;
        const int side = f.side, limit = f.limit;
        play(T, h.b, side, m);
        push(side ^ 1, limit - 1, atk ? lo : hi, atk ? hi : lo);
    }

    // The node on top has the value h.ret. What asked for it goes on.
    HD void giveBack() {   // lane 0
        const LFrame& f = fr(h.ply);
        const Val v = h.ret;
        if (f.base >= 0) { store(f.key, f.hand, f.limit, v, h.nodes - f.begin); h.top = f.base; if (h.result == RContra) { h.mode = MDone; return; } }
        if (!h.ply) {
            if (!v.pn) { h.result = RMate; h.maxPly = v.len; h.mode = MDone; return; }
            const int next = f.limit + 2;
            if (v.len >= Never || next > h.qhi) { h.result = RNoMate; h.maxPly = v.len; h.mode = MDone; return; }
            h.ply = -1;
            push(h.turn, next, Inf, Inf);
            return;
        }
        LFrame& p = fr(--h.ply);
        if (p.kind == LSelect) {
            const int i = p.base + p.choice;
            undo(T, h.b, p.side, g.k.mv[i]);
            s.putKid(i, v, g.k.ord[i]);
            if (p.side == Atk ? !v.pn : !v.dn && (p.choice < p.reg || v.len >= Never)) decided(p, i);
            else h.mode = LSelect;
        } else if (p.kind == LNeutral) {
            untake(p);
            if (!v.pn) tell(true); else h.mode = LNeutral;
        } else {   // LPrior
            const u32 m = g.k.mv[fr(p.node).base + p.i];
            undo(T, h.b, Def, m);
            if (!v.pn) { ++p.i; h.mode = LPrior; }
            else if (!mDrop(m)) tell(false);
            else {
                LFrame& q = pushPart(LFutile, p.node);
                q.drop = m; q.low = p.floor; q.high = p.limit;
            }
        }
    }

    // ---- Solver::Impl::neutral: the checker takes the block, which goes back to the defender. Is that
    // position mate within the limit? Lane 0, at the node of the defender.
    HD void startNeutral(int node, u32 drop, int limit) {
        LFrame& f = pushPart(LNeutral, node);
        f.drop = drop; f.limit = limit; f.i = 0; f.take[0] = f.take[1] = 0;
        if (limit < 0) return;
        const int t = mTo(drop), c = first(attackers(T, Now(h.b), h.b.king, Atk, h.b.occ)), p = h.b.cell[c] & 15;
        if (has(T.valid[Atk][vidx(p)], t)) f.take[0] = mvBoard(c, t, p, mBefore(drop), false);
        if (promotable(p) && (c < 27 || t < 27)) f.take[1] = mvBoard(c, t, p, mBefore(drop), true);
    }
    HD void untake(const LFrame& f) {
        const u32 u = hunit(mBefore(f.drop));
        h.b.hand[Atk] += u; h.b.hand[Def] -= u;
        undo(T, h.b, Atk, f.take[f.i - 1]);
        undo(T, h.b, Def, f.drop);
    }
    HD void neutral() {
        LFrame& f = fr(h.ply);
        while (f.i < 2) {
            const u32 m = f.take[f.i++];
            if (!m) continue;
            const u32 u = hunit(mBefore(f.drop));
            play(T, h.b, Def, f.drop);
            play(T, h.b, Atk, m);
            h.b.hand[Atk] -= u; h.b.hand[Def] += u;
            const B3 ch = attackers(T, Now(h.b), h.b.king, Atk, h.b.occ);
            if (has(ch, mTo(m)) || cnt(ch) > 1) { push(Def, f.limit, Inf, Inf); return; }
            untake(f);
        }
        tell(false);
    }
    // ---- Solver::Impl::blocks_are_futile. low, high: bounds of the longest reply before this square.
    HD void futile() {
        LFrame& f = fr(h.ply);
        if (f.stage) return;       // goes on in answer()
        const LFrame& d = fr(f.node);
        const bool lone = !d.reg && mTo(g.k.mv[d.base]) == mTo(f.drop);
        f.stage = lone ? 1 : 2;
        startNeutral(f.node, f.drop, lone ? 0 : f.low);
    }
    // ---- Solver::Impl::prior_within: is every reply before this square over within the limit?
    HD void prior() {
        LFrame& f = fr(h.ply);
        const LFrame& d = fr(f.node);
        for (; f.i < d.n; ++f.i) {
            const u32 m = g.k.mv[d.base + f.i];
            if (mDrop(m) && mTo(m) == mTo(f.drop)) break;
            if (mDrop(m) && mTo(m) == f.ignored) continue;
            if (!mDrop(m)) f.floor = 2;
            play(T, h.b, Def, m);
            push(Atk, f.limit - 1, Inf, Inf);
            return;
        }
        tell(true);
    }
    HD void bisect(LFrame& f) {
        if (f.low >= f.high) { tell(true); return; }
        f.mid = f.low + (f.high - f.low) / 4 * 2;
        f.stage = 4;
        const int node = f.node, mid = f.mid; const u32 drop = f.drop;
        LFrame& q = pushPart(LPrior, node);
        q.drop = drop; q.limit = mid; q.i = 0; q.ignored = -1; q.floor = 0;
    }
    // The part on top has the answer h.flag.
    HD void answer() {   // lane 0
        const bool x = h.flag;
        LFrame& p = fr(--h.ply);
        if (p.kind == LSelect) {            // the node asked about its interposition
            if (h.kind == KUseless && !h.ply) { h.result = x ? RMate : RNoMate; h.mode = MDone; return; }
            const int base = p.base, sq = mTo(g.k.mv[base + p.choice]);
            if (!x) { decided(p, base + p.choice); return; }
            for (int j = p.choice; j < p.n && mTo(g.k.mv[base + j]) == sq; ++j) g.k.ord[base + j] = Gone;
            h.mode = LSelect;
        } else if (p.kind == LPrior) {      // a reply that lasts too long
            if (!x) { tell(false); return; }
            p.ignored = mTo(g.k.mv[fr(p.node).base + p.i]);
            h.mode = LPrior;
        } else switch (p.stage) {           // LFutile
        case 1: tell(x); return;
        case 2:
            if (x) { tell(true); return; }
            if (p.high <= p.low) { tell(false); return; }
            p.stage = 3; startNeutral(p.node, p.drop, p.high); return;
        case 3:
            if (!x) { tell(false); return; }
            bisect(p); return;
        case 4:
            if (x) {
                p.high = p.mid;
                if (p.high <= p.low) { tell(false); return; }
                p.stage = 3; startNeutral(p.node, p.drop, p.high);
            } else { p.low = p.mid + 2; p.stage = 5; startNeutral(p.node, p.drop, p.low); }
            return;
        case 5:
            if (x) { tell(true); return; }
            bisect(p); return;
        }
    }

    HD void stepOnce() {
        const int m = h.mode;
        par.sync();
        if (m == LEnter) enter();
        else if (m == LSelect) select();
        else {
            if (par.lane() == 0) {
                if (m == LReturn) giveBack();
                else if (m == LBool) answer();
                else if (m == LNeutral) neutral();
                else if (m == LFutile) futile();
                else if (m == LPrior) prior();
            }
            par.sync();
        }
    }
};
