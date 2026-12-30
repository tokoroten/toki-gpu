// Mate search (does the attacker mate, yes or no) for one figure, written once for
// the CPU and for CUDA. One search is run by W lanes in lockstep: W=1 on the CPU,
// W=32 (one warp) on the GPU. The result and the node count do not depend on W.
//
// This is the df-pn search of Toki 99421a3 (CC0) as Session::prove runs it for a plain
// "does it mate" question: Pass::Direct for the first 16,384 nodes (scout), then
// Pass::Tactical and Pass::Main (initial_proof). Recursion, exceptions and allocation
// are gone; move order, estimates, thresholds, table and the treatment of refutations that
// depend on the path are Toki's, so that the node counts can be compared one to one.
// Figures with an attacking king are refused.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

#ifdef __CUDACC__
#define HD __host__ __device__ __forceinline__
#define HDN __host__ __device__ __noinline__
#else
#define HD inline
#define HDN inline
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

HD int popc(u32 x) {
#ifdef __CUDA_ARCH__
    return __popc(x);
#elif defined(_MSC_VER) && !defined(__clang__)
    return (int)__popcnt(x);
#else
    return __builtin_popcount(x);
#endif
}
HD int ctz(u32 x) {  // x != 0
#ifdef __CUDA_ARCH__
    return __ffs((int)x) - 1;
#elif defined(_MSC_VER) && !defined(__clang__)
    unsigned long i; _BitScanForward(&i, x); return (int)i;
#else
    return __builtin_ctz(x);
#endif
}
HD int msb(u32 x) {  // x != 0
#ifdef __CUDA_ARCH__
    return 31 - __clz((int)x);
#elif defined(_MSC_VER) && !defined(__clang__)
    unsigned long i; _BitScanReverse(&i, x); return (int)i;
#else
    return 31 - __builtin_clz(x);
#endif
}
HD u32 mn(u32 a, u32 b) { return a < b ? a : b; }
HD u32 mx32(u32 a, u32 b) { return a > b ? a : b; }

// ---------------------------------------------------------------- bitboards
struct B3 { u32 a, b, c; };
HD B3 mk(u32 a, u32 b, u32 c) { B3 r; r.a = a; r.b = b; r.c = c; return r; }
HD B3 operator&(B3 x, B3 y) { return mk(x.a & y.a, x.b & y.b, x.c & y.c); }
HD B3 operator|(B3 x, B3 y) { return mk(x.a | y.a, x.b | y.b, x.c | y.c); }
HD B3 operator^(B3 x, B3 y) { return mk(x.a ^ y.a, x.b ^ y.b, x.c ^ y.c); }
HD B3 andn(B3 x, B3 y) { return mk(x.a & ~y.a, x.b & ~y.b, x.c & ~y.c); }
HD bool any(B3 x) { return (x.a | x.b | x.c) != 0; }
HD B3 zero3() { return mk(0, 0, 0); }
HD B3 all3() { return mk(~0u, ~0u, (1u << 17) - 1); }
HD B3 sqb(int s) {
    u32 m = 1u << (s & 31);
    return mk(s < 32 ? m : 0, (s >> 5) == 1 ? m : 0, s >= 64 ? m : 0);
}
HD bool has(B3 x, int s) { return ((s < 32 ? x.a : s < 64 ? x.b : x.c) >> (s & 31)) & 1; }
HD int cnt(B3 x) { return popc(x.a) + popc(x.b) + popc(x.c); }
HD int first(B3 x) { return x.a ? ctz(x.a) : x.b ? 32 + ctz(x.b) : 64 + ctz(x.c); }
HD int pop(B3& x) {
    int s;
    if (x.a) { s = ctz(x.a); x.a &= x.a - 1; }
    else if (x.b) { s = 32 + ctz(x.b); x.b &= x.b - 1; }
    else { s = 64 + ctz(x.c); x.c &= x.c - 1; }
    return s;
}
HD bool many(B3 x) { return cnt(x) > 1; }

// ---------------------------------------------------------------- pieces
enum { Atk = 0, Def = 1 };
enum { Pawn = 1, Lance, Knight, Silver, Gold, Bishop, Rook, King, Tokin, PLance, PKnight, PSilver, Unused, Horse, Dragon };
HD int raw(int p) { return p & 7; }
HD bool promotable(int p) { return p > 0 && p < King && p != Gold; }
HD int grp(int p) { return p >= Horse ? King : p >= Tokin ? Gold : p; }
HD int rankOf(int s) { return s / 9; }
HD int fileOf(int s) { return s % 9; }

HD int hshift(int p) { return p == 1 ? 0 : p <= 6 ? 6 + 4 * (p - 2) : 25; }  // 0 6 10 14 18 22 25
HD u32 hunit(int p) { return 1u << hshift(p); }
HD u32 hfield(int p) { return (p == Pawn ? 31u : p >= Bishop ? 3u : 7u) << hshift(p); }
static const u32 Guard = (1u << 5) | (1u << 9) | (1u << 13) | (1u << 17) | (1u << 21) | (1u << 24) | (1u << 27);
HD bool covers(u32 a, u32 b) { return ((a - b) & ((1u << 5) | (1u << 9) | (1u << 13) | (1u << 17) | (1u << 21) | (1u << 24) | (1u << 27))) == 0; }
HD u32 hand_max(u32 a, u32 b) {
    const u32 G = (1u << 5) | (1u << 9) | (1u << 13) | (1u << 17) | (1u << 21) | (1u << 24) | (1u << 27);
    const u32 large = 1u << 5, small_ = (1u << 24) | (1u << 27), medium = G ^ large ^ small_;
    u32 borrow = (a - b) & G;
    u32 mask = borrow - (((borrow & large) >> 5) | ((borrow & medium) >> 3) | ((borrow & small_) >> 2));
    return a ^ ((a ^ b) & mask);
}
HD u32 hand_min(u32 a, u32 b) { return a ^ b ^ hand_max(a, b); }

// Move: bits 0-6 to, 7-13 from (80+p for a drop), 14 promotion, 16-19 kind before, 24-27 kind captured.
HD u32 mvBoard(int f, int t, int p, int cap, bool pr) { return (u32)t | (u32)f << 7 | (u32)pr << 14 | (u32)p << 16 | (u32)cap << 24; }
HD u32 mvDrop(int p, int t) { return (u32)t | (u32)(80 + p) << 7 | (u32)p << 16; }
HD int mTo(u32 m) { return m & 127; }
HD int mFrom(u32 m) { return (m >> 7) & 127; }
HD bool mDrop(u32 m) { return mFrom(m) >= 81; }
HD bool mProm(u32 m) { return (m >> 14) & 1; }
HD int mBefore(u32 m) { return (m >> 16) & 15; }
HD int mCap(u32 m) { return (m >> 24) & 15; }
HD int mAfter(u32 m) { return mBefore(m) + (mProm(m) ? 8 : 0); }

HD u32 required_before(u32 h, u32 m) {
    if (mDrop(m)) return h + hunit(mBefore(m));
    int c = mCap(m);
    if (c && (h & hfield(raw(c)))) return h - hunit(raw(c));
    return h;
}

// ---------------------------------------------------------------- tables
// Directions 0-3 go up in the square number, 4-7 down.
struct Tables {
    B3 ray[8][81], rookRay[81], bishRay[81];
    B3 step[2][5][81];     // pawn, knight, silver, gold, king
    B3 valid[2][4];        // 0: anywhere, 1: pawn and lance, 2: knight
    B3 zone;               // promotion zone of the attacker
    B3 zoneD;
    B3 file[9];
    u8 dirOf[81][81];      // 8 if not on a line
    B3 near2[81];          // within two squares
    u64 zob[32][81];
};
HD int dstep(int d) { const int v = d & 3; const int s = v == 0 ? 1 : v == 1 ? 9 : v == 2 ? 10 : 8; return d < 4 ? s : -s; }
HD int sidx(int g) { return g == Pawn ? 0 : g == Knight ? 1 : g == Silver ? 2 : g == Gold ? 3 : 4; }
HD int vidx(int p) { return p == Pawn || p == Lance ? 1 : p == Knight ? 2 : 0; }
static const u64 SideKey = 0x355ebaea97d26d3dULL;

inline void initTables(Tables& T) {
    memset(&T, 0, sizeof T);
    u64 seed = 0x6cf435623dd1b923ULL;
    for (int p = 0; p < 32; ++p) for (int s = 0; s < 81; ++s) {
        u64 k = (seed += 0x9e3779b97f4a7c15ULL);
        k = (k ^ (k >> 30)) * 0xbf58476d1ce4e5b9ULL;
        k = (k ^ (k >> 27)) * 0x94d049bb133111ebULL;
        T.zob[p][s] = k ^ (k >> 31);
    }
    const int dx[8] = {1, 0, 1, -1, -1, 0, -1, 1}, dy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    memset(T.dirOf, 8, sizeof T.dirOf);
    for (int s = 0; s < 81; ++s) {
        int x = s % 9, y = s / 9;
        for (int d = 0; d < 8; ++d)
            for (int i = 1; i < 9; ++i) {
                int u = x + dx[d] * i, v = y + dy[d] * i;
                if (u < 0 || v < 0 || u > 8 || v > 8) break;
                int t = v * 9 + u;
                T.ray[d][s] = T.ray[d][s] | sqb(t);
                T.dirOf[s][t] = (u8)d;
            }
        T.rookRay[s] = T.ray[0][s] | T.ray[1][s] | T.ray[4][s] | T.ray[5][s];
        T.bishRay[s] = T.ray[2][s] | T.ray[3][s] | T.ray[6][s] | T.ray[7][s];
        T.file[x] = T.file[x] | sqb(s);
        if (y < 3) T.zone = T.zone | sqb(s);
        if (y >= 6) T.zoneD = T.zoneD | sqb(s);
        for (int c = 0; c < 2; ++c) {
            int h = c == Atk ? y : 8 - y;
            T.valid[c][0] = T.valid[c][0] | sqb(s);
            if (h >= 1) T.valid[c][1] = T.valid[c][1] | sqb(s);
            if (h >= 2) T.valid[c][2] = T.valid[c][2] | sqb(s);
            for (int t = 0; t < 81; ++t) {
                int a = t % 9 - x, b = t / 9 - y;
                int up = c == Atk ? -b : b, aa = a < 0 ? -a : a, bb = b < 0 ? -b : b;
                int dist = aa > bb ? aa : bb;
                if (c == 0 && dist && dist <= 2) T.near2[s] = T.near2[s] | sqb(t);
                if (dist == 1) {
                    T.step[c][4][s] = T.step[c][4][s] | sqb(t);
                    if (aa == bb || up == 1) T.step[c][2][s] = T.step[c][2][s] | sqb(t);
                    if (up >= 0 || !aa) T.step[c][3][s] = T.step[c][3][s] | sqb(t);
                    if (up == 1 && !aa) T.step[c][0][s] = T.step[c][0][s] | sqb(t);
                }
                if (up == 2 && aa == 1) T.step[c][1][s] = T.step[c][1][s] | sqb(t);
            }
        }
    }
}

// Squares reached along a ray, up to and including the first man, for rays going up and down in the
// square number. No branches: the lanes of a warp look from different squares.
HD B3 slideUp(B3 r, B3 occ) {
    const B3 x = r & occ;   // x ^ (x - 1) is all ones if there is no man
    return mk(r.a & (x.a ^ (x.a - 1)), x.a ? 0 : r.b & (x.b ^ (x.b - 1)), (x.a | x.b) ? 0 : r.c & (x.c ^ (x.c - 1)));
}
HD B3 slideDown(B3 r, B3 occ) {
    const B3 x = r & occ;
    return mk((x.b | x.c) ? 0 : r.a & (~0u << msb(x.a | 1)), x.c ? 0 : r.b & (~0u << msb(x.b | 1)), r.c & (~0u << msb(x.c | 1)));
}
HD B3 slide(const Tables& T, int d, int s, B3 occ) { return d < 4 ? slideUp(T.ray[d][s], occ) : slideDown(T.ray[d][s], occ); }
HD B3 only(B3 x, bool f) { const u32 m = f ? ~0u : 0u; return mk(x.a & m, x.b & m, x.c & m); }
HD B3 rookAtt(const Tables& T, int s, B3 o) { return slide(T, 0, s, o) | slide(T, 1, s, o) | slide(T, 4, s, o) | slide(T, 5, s, o); }
HD B3 bishopAtt(const Tables& T, int s, B3 o) { return slide(T, 2, s, o) | slide(T, 3, s, o) | slide(T, 6, s, o) | slide(T, 7, s, o); }
HD B3 rookRays(const Tables& T, int s) { return T.rookRay[s]; }
HD B3 bishopRays(const Tables& T, int s) { return T.bishRay[s]; }
HD int fwd(int side) { return side == Atk ? 5 : 1; }  // the attacker moves towards lower ranks

// One way for all kinds: lanes with different men do the same work.
HD B3 attacksFrom(const Tables& T, int side, int p, int s, B3 occ) {
    const int q = raw(p), g = grp(p);
    const bool lance = p == Lance, far = q >= Bishop;
    B3 r = only(T.step[side][far || lance ? 4 : sidx(g)][s], !lance && !(far && g != King));
    if (far || lance) {
        const int o = q == Bishop ? 2 : 0, f = fwd(side);
        r = r | only(slideUp(T.ray[o][s], occ), far) | only(slideUp(T.ray[o + 1][s], occ), far || f == 1) |
            only(slideDown(T.ray[o + 4][s], occ), far) | only(slideDown(T.ray[o + 5][s], occ), far || f == 5);
    }
    return r;
}
// The full range with every other man removed.
HD B3 rangeFull(const Tables& T, int side, int p, int s) {
    int g = grp(p);
    if (g == Lance) return T.ray[fwd(side)][s];
    B3 r = zero3();
    if (g != Bishop && g != Rook) r = T.step[side][sidx(g)][s];
    if (raw(p) == Bishop) r = r | bishopRays(T, s);
    else if (raw(p) == Rook) r = r | rookRays(T, s);
    return r;
}
HD B3 between(const Tables& T, int s, int t) {
    int d = T.dirOf[s][t];
    if (d == 8) return zero3();
    return andn(andn(T.ray[d][s], T.ray[d][t]), sqb(t));
}

// ---------------------------------------------------------------- board
struct Bd {
    B3 occ, side[2], pc[2][9];
    u32 hand[2];
    u64 key;
    int king;     // of the defender
    u8 cell[84];  // side*16 + kind
};
HD void toggle(const Tables& T, Bd& b, int side, int p, int s) {
    B3 m = sqb(s);
    b.occ = b.occ ^ m;
    b.side[side] = b.side[side] ^ m;
    int g = grp(p);
    b.pc[side][g] = b.pc[side][g] ^ m;
    if (p >= Horse) b.pc[side][raw(p)] = b.pc[side][raw(p)] ^ m;
    b.key ^= T.zob[side * 16 + p][s];
}
HD void play(const Tables& T, Bd& b, int side, u32 m) {
    int t = mTo(m), p = mBefore(m), c = mCap(m);
    if (mDrop(m)) b.hand[side] -= hunit(p);
    else { toggle(T, b, side, p, mFrom(m)); b.cell[mFrom(m)] = 0; }
    if (c) { toggle(T, b, side ^ 1, c, t); b.hand[side] += hunit(raw(c)); }
    int a = mAfter(m);
    toggle(T, b, side, a, t);
    b.cell[t] = (u8)(side * 16 + a);
    if (p == King && side == Def) b.king = t;
}
HD void undo(const Tables& T, Bd& b, int side, u32 m) {
    int t = mTo(m), p = mBefore(m), c = mCap(m);
    toggle(T, b, side, mAfter(m), t);
    b.cell[t] = 0;
    if (c) { b.hand[side] -= hunit(raw(c)); toggle(T, b, side ^ 1, c, t); b.cell[t] = (u8)((side ^ 1) * 16 + c); }
    if (mDrop(m)) b.hand[side] += hunit(p);
    else {
        int f = mFrom(m);
        toggle(T, b, side, p, f);
        b.cell[f] = (u8)(side * 16 + p);
        if (p == King && side == Def) b.king = f;
    }
}
HD u64 key_after(const Tables& T, const Bd& b, int side, u32 m) {
    u64 k = b.key ^ T.zob[side * 16 + mAfter(m)][mTo(m)];
    if (!mDrop(m)) k ^= T.zob[side * 16 + mBefore(m)][mFrom(m)];
    if (mCap(m)) k ^= T.zob[(side ^ 1) * 16 + mCap(m)][mTo(m)];
    return k;
}
HD u32 hand_after(const Bd& b, int side, u32 m) {
    u32 h = b.hand[side];
    if (mDrop(m)) return h - hunit(mBefore(m));
    return mCap(m) ? h + hunit(raw(mCap(m))) : h;
}

// The board as it is, or after one move of the attacker, without changing it.
struct Now {
    const Bd& b;
    HD Now(const Bd& x) : b(x) {}
    HD B3 men(int s, int g) const { return b.pc[s][g]; }
    HD B3 occ() const { return b.occ; }
    HD B3 own(int s) const { return b.side[s]; }
};
struct After {
    const Bd& b;
    B3 from, to, o;
    int g, r;
    HD After(const Bd& x, u32 m) : b(x) {
        to = sqb(mTo(m));
        from = mDrop(m) ? zero3() : sqb(mFrom(m));
        o = andn(b.occ, from) | to;
        int p = mAfter(m);
        g = grp(p);
        r = p >= Horse ? raw(p) : g;
    }
    HD B3 men(int s, int i) const {
        if (s == Def) return andn(b.pc[Def][i], to);
        B3 v = andn(b.pc[Atk][i], from);
        return i == g || i == r ? v | to : v;
    }
    HD B3 occ() const { return o; }
    HD B3 own(int s) const { return s == Def ? andn(b.side[Def], to) : andn(b.side[Atk], from) | to; }
};
// Men of a side that attack a square, for a given occupancy.
template<class V> HD B3 attackers(const Tables& T, const V& v, int t, int by, B3 occ) {
    int o = by ^ 1;
    B3 r = (T.step[o][0][t] & v.men(by, Pawn)) | (T.step[o][1][t] & v.men(by, Knight)) |
           (T.step[o][2][t] & v.men(by, Silver)) | (T.step[o][3][t] & v.men(by, Gold)) |
           (T.step[o][4][t] & v.men(by, King));
    B3 R = v.men(by, Rook), B = v.men(by, Bishop), L = v.men(by, Lance);
    // The few sliders that look at the square, one by one: is anything between?
    B3 c = (T.rookRay[t] & R) | (T.bishRay[t] & B) | (T.ray[fwd(o)][t] & L);
    while (any(c)) {
        const int s = pop(c), d = T.dirOf[t][s];
        const B3 q = sqb(s);
        if (!any(andn(andn(T.ray[d][t], T.ray[d][s]), q) & occ)) r = r | q;
    }
    return r;
}
// With a single check (from ch): would the king be open to a slider if this man left its square? A reply
// takes the checker or stands between, on another line, so a man like this never has one.
template<class V> HD bool pinned(const Tables& T, const V& v, int k, int s, B3 occ, B3 ch) {
    const int d = T.dirOf[k][s];
    if (d == 8) return false;
    B3 sl = v.men(Atk, (d & 2) ? Bishop : Rook);
    if (d == 1) sl = sl | v.men(Atk, Lance);
    if (!any(T.ray[d][s] & sl)) return false;
    return any(andn(slide(T, d, k, andn(occ, sqb(s))) & sl, ch));   // the checker itself may stand before the man
}
// Is the defending king, now in check, without a legal reply? flightsDone: it has no square to go to.
template<class V> HD bool mated(const Tables& T, const V& v, u32 dhand, bool flightsDone = false) {
    const int k = v.b.king;
    const B3 occ = v.occ(), kb = sqb(k), kingless = andn(occ, kb);
    B3 f = andn(T.step[0][4][k], v.own(Def));
    if (!flightsDone) while (any(f)) if (!any(attackers(T, v, pop(f), Atk, kingless))) return false;
    B3 ch = attackers(T, v, k, Atk, occ);
    if (cnt(ch) != 1) return any(ch);
    const int c = first(ch);
    B3 bt = between(T, k, c);
    if (any(bt) && dhand) {
        if (dhand & (hfield(Silver) | hfield(Gold) | hfield(Bishop) | hfield(Rook))) return false;
        if ((dhand & hfield(Lance)) && any(bt & T.valid[Def][1])) return false;
        if ((dhand & hfield(Knight)) && any(bt & T.valid[Def][2])) return false;
        if (dhand & hfield(Pawn)) {
            B3 pw = v.men(Def, Pawn), q = bt & T.valid[Def][1];
            while (any(q)) if (!any(pw & T.file[fileOf(pop(q))])) return false;
        }
    }
    B3 dst = bt | ch;
    while (any(dst)) {
        int t = pop(dst);
        B3 src = andn(attackers(T, v, t, Def, occ), kb);
        while (any(src)) {
            int s = pop(src);
            if (!pinned(T, v, k, s, occ, ch)) return false;
        }
    }
    return true;
}
template<class V> HD u32 need_for_blocks(const Tables& T, const V& v, u32 ah, u32 dh) {
    if (!ah) return 0;
    const int k = v.b.king;
    B3 ch = attackers(T, v, k, Atk, v.occ());
    if (cnt(ch) != 1 || !any(between(T, k, first(ch)))) return 0;
    for (int p = Pawn; p <= Rook; ++p) if (dh & hfield(p)) ah &= ~hfield(p);
    return ah;
}

// ---------------------------------------------------------------- search data
static const u32 Inf = 1000000000u;
static const int MaxPly = 512;       // Toki allows 4096; deeper lines go back to the CPU
static const int MaxGen = 512;       // moves in one position
static const int Arena = 8192;       // children on the whole path
static const int NoRep = 65535;

// Same meaning as Value in Toki.
#if defined(PROF) && defined(__CUDACC__)
__device__ unsigned long long profT[8];
#ifdef __CUDA_ARCH__
#define TICK(i) do { par.sync(); if (par.lane() == 0) { long long n_ = clock64(); atomicAdd(&profT[i], (unsigned long long)(n_ - tick)); tick = n_; } } while (0)
#define TICK0 long long tick = clock64()
#else
#define TICK(i)
#define TICK0
#endif
#else
#define TICK(i)
#define TICK0
#endif
struct Val { u32 pn, dn, hand; u16 len, best, lo, hi; };
HD Val vEst(u32 p, u32 d, u32 h) { Val v; v.pn = p; v.dn = d; v.hand = h; v.len = 0; v.best = 0; v.lo = NoRep; v.hi = 0; return v; }
HD Val vWin(u32 h, u32 len, u32 best) { Val v = vEst(0, Inf, h); v.len = (u16)mn(len, 65534); v.best = (u16)best; return v; }
HD Val vLose(u32 h) { return vEst(Inf, 0, h); }

// Slot: the format of Toki, bit for bit. The bucket number supplies the low 13 bits.
struct Slot { u64 tag, data; };
struct alignas(64) Bucket {
    u64 tag[4], data[4];   // as in Toki: all tags in one 32-byte sector
    HD Slot get(int i) const { Slot e; e.tag = tag[i]; e.data = data[i]; return e; }
    HD void set(int i, const Slot& e) { tag[i] = e.tag; data[i] = e.data; }
};
enum { TOpen = 0, TWin = 1, TLoss = 2, TCond = 3 };
static const u64 IdxBits = 8191;
HD int slotType(const Slot& e) { return (int)(e.tag & 3); }
HD u32 enc(u32 n) { if (n < 2048) return n; int e = msb(n) + 1 - 12; return 2048 + ((u32)e << 6) + ((n >> (5 + e)) & 63); }
HD u32 dec(u32 n) { return n < 2048 ? n : (64 + (n & 63)) << (5 + ((n - 2048) >> 6)); }
HD int stockOf(int p) { return p == 1 ? 18 : p <= 5 ? 4 : 2; }
HD u32 hnum(u32 h, int p) { return (h & hfield(p)) >> hshift(p); }
HD u32 encHand(u32 h) { u32 n = 0; for (int p = Rook; p >= Pawn; --p) n = n * (stockOf(p) + 1) + hnum(h, p); return n; }
HD u32 slotHand(const Slot& e) {
    if (slotType(e) != TCond) return (u32)e.data & ((1u << 27) - 1) & ~((1u << 5) | (1u << 9) | (1u << 13) | (1u << 17) | (1u << 21) | (1u << 24) | (1u << 27));
    u32 n = ((u32)(e.tag & IdxBits) >> 2) | (((u32)(e.data >> 56) & 63) << 11), h = 0;
    for (int p = Pawn; p <= Rook; ++p) { u32 q = stockOf(p) + 1; h += hunit(p) * (n % q); n /= q; }
    return h;
}
HD u32 slotPriority(const Slot& e) {  // not for conditional entries
    u32 w = (u32)(e.tag & IdxBits) >> 2;
    if (slotType(e) == TOpen) { w &= 255; return w < 128 ? w : (16 + (w & 15)) << (3 + ((w - 128) >> 4)); }
    return (w | ((u32)(e.data >> 59) << 11)) + 64u;
}
HD int condHi(const Slot& e) { return (int)((e.data >> 44) & 4095); }
HD Val readSlot(const Slot& e) {
    u32 h = slotHand(e);
    u32 best = (u32)(e.data >> 27) & 65535;
    switch (slotType(e)) {
    case TWin: return vWin(h, (u32)(e.data >> 43) & 65535, best);
    case TOpen: {
        Val v = vEst(dec((u32)(e.data >> 43) & 4095), dec((u32)(e.data >> 55) | ((u32)(e.tag & IdxBits) >> 10 << 9)), h);
        v.best = (u16)best;
        return v;
    }
    case TLoss: { Val v = vLose(h); v.best = (u16)best; return v; }
    default: { Val v = vLose(h); v.lo = (u16)((e.data >> 32) & 4095); v.hi = (u16)condHi(e); return v; }
    }
}
HD Slot mkSlot(u64 key, const Val& v, u32 weight) {
    Slot e;
    const u64 tag = key & ~IdxBits;
    if (v.lo != NoRep) {
        u32 q = encHand(v.hand);
        e.tag = tag | TCond | ((q & 2047) << 2);
        e.data = weight | ((u64)v.lo << 32) | ((u64)v.hi << 44) | ((u64)(q >> 11) << 56);
        return e;
    }
    u64 data = v.hand | ((u64)v.best << 27);
    if (!v.pn || !v.dn) {
        weight = mn(65535u, weight);
        e.tag = tag | (!v.pn ? TWin : TLoss) | ((weight & 2047) << 2);
        e.data = data | ((u64)v.len << 43) | ((u64)(weight >> 11) << 59);
        return e;
    }
    if (weight >= 128) { u32 q = msb(weight) + 1 - 8; weight = mn(255u, 128 + (q << 4) + ((weight >> (q + 3)) & 15)); }
    const u32 d = enc(v.dn);
    e.tag = tag | (weight << 2) | ((d >> 9) << 10);
    e.data = data | ((u64)enc(v.pn) << 43) | ((u64)d << 55);
    return e;
}

struct Frame {
    u64 key;       // with the side to move
    u32 hand, id;
    u32 thp, thd, begin, need;
    int base, n, choice, sym;
    u64 context;   // where a mating check is remembered, 0 if nowhere
    B3 area;       // free flights at an attacking node, guarded squares at a defending one
    int preferred;
    u32 move;      // the move being tried
    u32 pad;
};
// Children of the nodes on the path, one array per field.
struct Kids { u32 mv[Arena], pn[Arena], dn[Arena], hand[Arena], lb[Arena], dep[Arena], ord[Arena]; };
// CheckHints: only the order of moves and first estimates depend on it.
struct Hints { u32 history[1 << 14]; u64 slots[1 << 17]; };   // history: wins, visits << 16
struct Slow { Frame fr[MaxPly + 2]; Kids k; Hints hints; };

enum { MEnter = 0, MSelect = 1, MReturn = 2, MDone = 3 };
enum { RNone = 0, RMate = 1, RNoMate = 2, RNodes = 3, RDepth = 4, RArena = 5, RContra = 6, ROpen = 7, RWide = 8 };
enum { Direct = 0, Tactical = 1, Main = 2 };
static const u32 QuickProof = 1u << 14, Assess = 1u << 15;

// The small state of a search. In shared memory on the GPU.
struct Hot {
    Bd b;
    int mode, ply, result, top;   // top: first free place of the arena
    u32 nodes, budget, nextId, limit, assess;   // budget: of the question, limit: of the pass
    int maxPly, turn, sym, pass;
    u32 spent;                    // nodes spent on the group
    int group, item, round;       // the caller's place in its work
    u32 thp, thd;                 // thresholds of the node about to be entered
    Val ret;                      // value of the node just finished
    B3 ctl;
    int query;                    // number of the figure, -1 if idle
    int pawnMate;                 // mate by a pawn drop is legal (ufz=allow)
    int kind, qlo, qhi, flag;     // for length.h
    u16 path[256];                // how many nodes of the path have this low byte
    u8 list[84];
    u16 cand[MaxGen];
};

// ---------------------------------------------------------------- lanes
struct One {  // a single lane
    static const int W = 1;
    HD int lane() const { return 0; }
    HD void sync() const {}
    HD u32 ballot(bool p) const { return p; }
    HD u32 scan(u32 x, u32& tot) const { tot = x; return 0; }
    HD u32 orr(u32 x) const { return x; }
};
#ifdef __CUDACC__
struct Warp {  // the 32 threads of a warp
    static const int W = 32;
    int l;
    __device__ __forceinline__ int lane() const { return l; }
    __device__ __forceinline__ void sync() const { __syncwarp(); }
    __device__ __forceinline__ u32 ballot(bool p) const { return __ballot_sync(~0u, p); }
    __device__ __forceinline__ u32 scan(u32 x, u32& tot) const {
        u32 s = x;
        for (int o = 1; o < 32; o <<= 1) { u32 y = __shfl_up_sync(~0u, s, o); if (l >= o) s += y; }
        tot = __shfl_sync(~0u, s, 31);
        return s - x;
    }
    __device__ __forceinline__ u32 orr(u32 x) const {
        return __reduce_or_sync(~0u, x);
    }
};
#endif

// Best child so far, with a total order that does not depend on how the children
// are split among the lanes. It is the order of the loop in Toki.
struct Pick { u32 best, second, chosen, rank, idx, largest, sum, active; };
HD bool better(const Pick& x, const Pick& y) {
    if (x.best != y.best) return x.best < y.best;
    if (x.chosen != y.chosen) return x.chosen > y.chosen;
    if (x.rank != y.rank) return x.rank > y.rank;
    return x.idx < y.idx;
}
HD Pick join(const Pick& x, const Pick& y) {
    const bool f = better(x, y);
    Pick r = f ? x : y;
    r.second = mn(mn(x.second, y.second), f ? y.best : x.best);
    r.largest = mx32(x.largest, y.largest);
    r.sum = mn(2 * Inf, x.sum + y.sum);
    r.active = x.active + y.active;
    return r;
}
HD u32 share(u32 x) { return (x + 3) / 4; }
// proof_numbers.hpp, sum_bound<4>
HD u32 sum_bound(u32 bound, u32 total, u32 largest, u32 cur) {
    if (bound == Inf) return Inf;
    u32 gap = bound - total, base = share(cur), spare = share(largest) - base;
    if (gap <= spare) return (base + gap - 1) * 4 + 1;
    return largest + (gap - spare);
}
// proof_numbers.hpp, smooth_cost and smooth_bound
HD u32 smooth_cost(int side, u32 d, u32 p) {
    const u32 width = side == Atk ? 2 : 1, scale = side == Atk ? 3 : 1;
    if (!d) return 0;
    if (d == 1) return 1;
    return (u32)(((u64)d * d - 1) / (width * (d + (u64)p * scale)) + 1);
}
HD bool meets(u32 x, u64 t, u64 r) { return (u64)x * x > t * (x + r); }
HD u32 smooth_bound(int side, u32 bound, u32 total, u32 residual, u32 d, u32 p) {
    if (bound == Inf) return Inf;
    const u32 width = side == Atk ? 2 : 1, scale = side == Atk ? 3 : 1;
    const u32 quota = bound - total + smooth_cost(side, d, p), cap = residual + quota;
    const u64 r = (u64)p * scale, t = (u64)(quota - 1) * width;
    if (t >= cap || !meets(cap, t, r)) return cap;
    u32 x = (u32)((t + sqrt((double)t * (t + 4. * r))) * .5) + 1;
    if (meets(x - 1, t, r)) --x;
    if (!meets(x, t, r)) ++x;
    return mn(cap, x);
}
HD u64 estimate_key(u64 key, u32 hand) { const u64 q = (u64)hand * 0x9e3779b97f4a7c15ULL; return key ^ q ^ (q >> 32); }
HD int rating(u32 e) {  // Sample::score
    const int w = (int)(e & 65535), n = (int)(e >> 16);
    return n ? (int)(signed char)((32 * w + 256) / (n + 16) - 16) : 0;
}
HD int bitWidth(u32 x) { return x ? msb(x) + 1 : 0; }
HD int family(int side, int n, u32 m, int open) {
    return (side << 13) + (bitWidth((u32)n) << 9) + ((open < 7 ? open : 7) << 6) + mAfter(m) + 16 * mDrop(m) + 32 * (mCap(m) != 0);
}
HD int mirSq(int s) { return s / 9 * 9 + 8 - s % 9; }
HD u32 mirCode(u32 m) {  // the low 15 bits
    int f = mFrom(m);
    return (u32)mirSq(mTo(m)) | (u32)(f >= 81 ? f : mirSq(f)) << 7 | (m & (1u << 14));
}
HDN bool symmetric(const Bd& b) {
    if (fileOf(b.king) != 4) return false;
    for (int s = 0; s < 81; ++s) if (b.cell[s] != b.cell[mirSq(s)]) return false;
    return true;
}

// Direct1: a program for the first pass alone, smaller and faster than the one for all passes.
template<class P, bool Direct1 = false> struct Search {
    const Tables& T;
    Hot& h;
    Slow& g;
    Bucket* tt;
    u32* live;      // one bit for each bucket written in this search
    u32 mask;       // number of buckets - 1
    P par;
    HD Search(const Tables& t, Hot& x, Slow& s, Bucket* b, u32* l, u32 m, P p) : T(t), h(x), g(s), tt(b), live(l), mask(m), par(p) {}

    HD B3 or3(B3 x) const { return mk(par.orr(x.a), par.orr(x.b), par.orr(x.c)); }
    // Write the squares of a set to h.list in ascending order, return how many.
    HD int listSquares(B3 v) {
        int na = popc(v.a), nb = popc(v.b), n = na + nb + popc(v.c);
        if (P::W == 1) { int i = 0; while (any(v)) h.list[i++] = (u8)pop(v); return n; }
        const int l = par.lane();
        const u32 low = (1u << l) - 1;
        if ((v.a >> l) & 1) h.list[popc(v.a & low)] = (u8)l;
        if ((v.b >> l) & 1) h.list[na + popc(v.b & low)] = (u8)(32 + l);
        if ((v.c >> l) & 1) h.list[na + nb + popc(v.c & low)] = (u8)(64 + l);
        par.sync();
        return n;
    }
    HD void add(int i, u32 m) { if (i < Arena) g.k.mv[i] = m; }
    // Squares guarded by the attacker with the defending king removed.
    // h.list holds the attacker's men.
    HD B3 control(int men) {
        B3 occ = andn(h.b.occ, sqb(h.b.king)), c = zero3();
        for (int i = par.lane(); i < men; i += P::W) { int s = h.list[i]; c = c | attacksFrom(T, Atk, h.b.cell[s] & 15, s, occ); }
        return or3(c);
    }
    HD B3 target(int p, int k, B3 occ, B3 br, B3 rr, B3 nb) const {
        switch (p) {
        case Lance: return slide(T, 1, k, occ);
        case Bishop: return br;
        case Rook: return rr;
        case Horse: return br | nb;
        case Dragon: return rr | nb;
        case King: return zero3();
        default: return T.step[Def][sidx(grp(p))][k];
        }
    }

    // Board::checks. Order: by the square of the man, by destination with the
    // promotion first, then drops from the rook down to the pawn.
    HD int checks(int base) {
        const Bd& b = h.b;
        const int k = b.king;
        const B3 occ = b.occ, ours = b.side[Atk];
        int men = listSquares(ours);
        // A man of ours alone between one of our sliders and the king.
        B3 disc = zero3();
        for (int d = par.lane(); d < 8; d += P::W) {
            B3 r = T.ray[d][k], sl = (d & 2) ? b.pc[Atk][Bishop] : b.pc[Atk][Rook];
            if (d == 1) sl = sl | b.pc[Atk][Lance];
            if (!any(r & sl)) continue;
            B3 f = slide(T, d, k, occ) & ours;
            if (!any(f)) continue;
            if (any(slide(T, d, first(f), occ) & sl)) disc = disc | f;
        }
        disc = or3(disc);
        B3 one = zero3();   // a lane for each direction from the king
        if (P::W > 1 && par.lane() < 8) one = slide(T, par.lane(), k, occ);
        const bool diag = (par.lane() & 2) != 0;
        const B3 br = P::W > 1 ? or3(only(one, diag)) : bishopAtt(T, k, occ), rr = P::W > 1 ? or3(only(one, !diag)) : rookAtt(T, k, occ), nb = T.step[0][4][k];
        int n = 0;
        const int tasks = men + 7;
        for (int c = 0; c < tasks; c += P::W) {
            const int i = c + par.lane();
            B3 prom = zero3(), norm = zero3();
            int s = 0, p = 0;
            bool dropTask = false;
            if (i < men) {
                s = h.list[i]; p = b.cell[s] & 15;
                B3 open = has(disc, s) ? andn(all3(), T.ray[T.dirOf[k][s]][k]) : zero3();
                B3 to = andn(attacksFrom(T, Atk, p, s, occ), ours);
                norm = to & (target(p, k, occ, br, rr, nb) | open) & T.valid[Atk][vidx(p)];
                if (promotable(p)) {
                    prom = to & (target(p + 8, k, occ, br, rr, nb) | open);
                    if (s >= 27) prom = prom & T.zone;
                }
            } else if (i < tasks) {
                p = Rook - (i - men);
                if (b.hand[Atk] & hfield(p)) {
                    dropTask = true;
                    norm = andn(target(p, k, occ, br, rr, nb), occ) & T.valid[Atk][vidx(p)];
                    if (p == Pawn && any(norm)) {
                        int t = first(norm);
                        if (any(b.pc[Atk][Pawn] & T.file[fileOf(t)]) || (!h.pawnMate && mated(T, After(b, mvDrop(Pawn, t)), b.hand[Def]))) norm = zero3();
                    }
                }
            }
            u32 tot, at = par.scan(cnt(prom) + cnt(norm), tot);
            int w = base + n + (int)at;
            B3 u = prom | norm;
            while (any(u)) {
                int t = pop(u);
                if (dropTask) { add(w++, mvDrop(p, t)); continue; }
                int cap = b.cell[t] & 15;
                if (has(prom, t)) add(w++, mvBoard(s, t, p, cap, true));
                if (has(norm, t)) add(w++, mvBoard(s, t, p, cap, false));
            }
            n += (int)tot;
        }
        par.sync();
        return n;
    }

    // Board::evasions with near_first: the king, captures of the checker, then
    // square by square away from the king the board moves and the drops.
    HD int evasions(int base, u32& need, B3& ctl) {
        const Bd& b = h.b;
        const int k = b.king;
        ctl = control(listSquares(b.side[Atk]));
        const B3 f = andn(andn(T.step[0][4][k], b.side[Def]), ctl);
        int n = cnt(f);
        if (P::W == 1) { B3 v = f; int i = 0; while (any(v)) { int t = pop(v); add(base + i++, mvBoard(k, t, King, b.cell[t] & 15, false)); } }
        else {
            int d = par.lane();
            if (d < 8 && any(T.ray[d][k])) {
                int t = k + dstep(d);
                if (has(f, t)) {
                    B3 low = f; int r = 0;
                    while (any(low)) { if (pop(low) >= t) break; ++r; }
                    add(base + r, mvBoard(k, t, King, b.cell[t] & 15, false));
                }
            }
        }
        need = 0;
        const Now v(b);
        const B3 ch = attackers(T, v, k, Atk, b.occ);
        if (cnt(ch) == 1) {
            const int c = first(ch);
            const int len = cnt(between(T, k, c)), st = len ? dstep(T.dirOf[k][c]) : 0;
            if (len) {
                need = b.hand[Atk];
                for (int p = Pawn; p <= Rook; ++p) if (b.hand[Def] & hfield(p)) need &= ~hfield(p);
            }
            for (int q = 0; q <= len; q += P::W) {
                const int i = q + par.lane();
                const int t = i == 0 ? c : k + st * i;
                B3 src = zero3();
                u32 drops = 0;
                int count = 0;
                if (i <= len) {
                    B3 u = andn(attackers(T, v, t, Def, b.occ), sqb(k));
                    while (any(u)) {
                        int s = pop(u), p = b.cell[s] & 15;
                        if (pinned(T, v, k, s, b.occ, ch)) continue;
                        src = src | sqb(s);
                        count += (promotable(p) && (s >= 54 || t >= 54)) + has(T.valid[Def][vidx(p)], t);
                    }
                    if (i) for (int p = Pawn; p <= Rook; ++p)
                        if ((b.hand[Def] & hfield(p)) && has(T.valid[Def][vidx(p)], t) &&
                            !(p == Pawn && any(b.pc[Def][Pawn] & T.file[fileOf(t)]))) { drops |= 1u << p; ++count; }
                }
                u32 tot, at = par.scan(count, tot);
                int w = base + n + (int)at;
                while (any(src)) {
                    int s = pop(src), p = b.cell[s] & 15, cap = b.cell[t] & 15;
                    if (promotable(p) && (s >= 54 || t >= 54)) add(w++, mvBoard(s, t, p, cap, true));
                    if (has(T.valid[Def][vidx(p)], t)) add(w++, mvBoard(s, t, p, cap, false));
                }
                for (; drops; drops &= drops - 1) add(w++, mvDrop(ctz(drops), t));
                n += (int)tot;
            }
        }
        par.sync();
        return n;
    }

    // ------------------------------------------------------------ table
    HD bool alive(u64 key) const { u32 i = (u32)key & mask; return (live[i >> 5] >> (i & 31)) & 1; }
    // Solver::Impl::probe without a restricted history. False: nothing known.
    // last: the nearest node of the path with the same side to move.
    HD bool probe(u64 key, u32 hand, int ply, Val& out, int last) const {
        if (h.path[key & 255])
            for (int i = last; i >= 0; i -= 2)
                if (g.fr[i].key == key && covers(g.fr[i].hand, hand)) {
                    out = vLose(g.fr[i].hand);
                    out.lo = out.hi = (u16)i;
                    return true;
                }
        if (!alive(key)) return false;
        const Bucket& bk = tt[key & mask];
        bool found = false, win = false;
        for (int i = 0; i < 4; ++i) {
            const u64 tag = bk.tag[i];
            if (!tag) break;
            if ((tag ^ key) & ~IdxBits) continue;
            const Slot e = bk.get(i);
            const u32 eh = slotHand(e);
            const int t = slotType(e);
            if (t == TOpen) { if (eh == hand && !win) { out = readSlot(e); found = true; } continue; }
            if (t == TWin) {
                if (!covers(hand, eh)) continue;
                Val u = readSlot(e);
                if (!win || u.len < out.len) out = u;
                win = found = true;
                continue;
            }
            if (!covers(eh, hand)) continue;
            Val u = readSlot(e);
            if (t == TCond && (u.hi >= ply || g.fr[u.hi].id != (u32)e.data)) continue;
            out = u;
            return true;
        }
        return found;
    }
    // Solver::Impl::save, by lane 0.
    HD void save(u64 key, const Val& v, int ply, u32 effort) {
        const u32 bi = (u32)key & mask;
        Bucket& bk = tt[bi];
        if (!((live[bi >> 5] >> (bi & 31)) & 1)) {
            for (int i = 0; i < 4; ++i) bk.tag[i] = 0;
            live[bi >> 5] |= 1u << (bi & 31);
        }
        const bool mate = !v.pn, solved = mate || !v.dn, cond = v.lo != NoRep, firm = solved && !cond;
        int target = -1;
        u32 worst = ~0u, previous = 0;
        if (firm) for (int i = 0; i < 4; ++i) {
            const Slot e = bk.get(i);
            if (!e.tag) break;
            if ((e.tag ^ key) & ~IdxBits) continue;
            if (mate ? slotType(e) == TLoss && covers(slotHand(e), v.hand) : slotType(e) == TWin && covers(v.hand, slotHand(e))) {
                h.result = RContra;
                return;
            }
        }
        for (int i = 0; i < 4; ++i) {
            const Slot e = bk.get(i);
            if (!e.tag) { target = i; break; }
            const int t = slotType(e);
            if (!((e.tag ^ key) & ~IdxBits)) {
                const u32 eh = slotHand(e);
                if (firm && t != TCond) {
                    const u32 el = (u32)(e.data >> 43) & 65535;
                    if (t == TWin && mate) {
                        if (covers(v.hand, eh) && el <= v.len) return;
                        if (covers(eh, v.hand) && v.len <= el) { target = i; break; }
                    } else if (t == TLoss && !mate) {
                        if (covers(eh, v.hand)) return;
                        if (covers(v.hand, eh)) { target = i; break; }
                    } else if (t == TOpen && (mate ? covers(eh, v.hand) : covers(v.hand, eh))) { target = i; break; }
                }
                if (v.hand == eh) {
                    if (t == TOpen) previous = slotPriority(e);
                    if (t == TOpen || t == TCond || firm) {
                        if (t == TWin && mate && ((u32)(e.data >> 43) & 65535) < v.len) return;
                        target = i;
                        break;
                    }
                    if (!solved) return;
                }
            }
            const u32 pr = t == TCond ? (condHi(e) < ply && g.fr[condHi(e)].id == (u32)e.data ? 200u : 0u) : slotPriority(e);
            if (pr < worst) { worst = pr; target = i; }
        }
        bk.set(target, mkSlot(key, v, cond ? g.fr[v.hi].id : effort + previous));
    }

    // ------------------------------------------------------------ steps
    // Forget the table, for the first question about a figure.
    HD void fresh() {
        for (u32 i = par.lane(); i <= mask >> 5; i += P::W) live[i] = 0;
        if (par.lane() == 0) h.nextId = 0;
        par.sync();
    }
    // A new question: h.b, h.turn and h.budget are set. The table goes on.
    HD void begin() {
        // Numbers of nodes are used once per table. A question has fewer than 2^28.
        const bool worn = h.nextId > 0xe0000000u;
        par.sync();
        if (worn) fresh();
        if (par.lane() == 0) { h.nodes = 0; h.maxPly = 0; }
        par.sync();
        startPass(Direct);
    }
    // h.b is the root. Solver::Impl::raw_value first.
    HD void startPass(int pass) {
        if (par.lane() == 0) {
            h.pass = pass; h.mode = MEnter; h.ply = 0; h.result = RNone; h.top = 0;
            h.thp = h.thd = pass == Direct ? Inf - 1 : Inf;
            h.limit = pass == Main ? h.budget : mn(h.budget, h.nodes + (pass == Direct ? QuickProof : 1u << 20));
            h.assess = h.nodes + Assess;
            h.sym = symmetric(h.b);
        }
        par.sync();
        for (int i = par.lane(); i < 256; i += P::W) h.path[i] = 0;
        if (pass == Tactical) {
            for (int i = par.lane(); i < 1 << 14; i += P::W) g.hints.history[i] = 0;
            for (int i = par.lane(); i < 1 << 16; i += P::W) g.hints.slots[i] = 0;
        } else if (pass == Main)
            for (int i = par.lane(); i < 1 << 17; i += P::W) g.hints.slots[i] = 0;
        par.sync();
        if (pass != Tactical && par.lane() == 0) {
            const u32 a = h.b.hand[Atk];
            Val v = vEst(1, 1, a);
            if (probe(h.turn == Atk ? h.b.key : h.b.key ^ SideKey, a, 0, v, -1) && (!v.pn || !v.dn)) stop(!v.pn ? RMate : RNoMate);
        }
        par.sync();
    }
    // The pass has ended. True if the question goes on with another one, which
    // needs the root position back in h.b first.
    HD int pass() const { return Direct1 ? Direct : h.pass; }
    HD int nextPass() const {
        if (h.pass == Direct && (h.result == RNodes || h.result == ROpen) && h.nodes < h.budget) return Tactical;
        if (h.pass == Tactical && (h.result == RWide || (h.result == RNodes && h.nodes < h.budget))) return Main;
        return -1;
    }
    HD int sideAt(int ply) const { return (h.turn + ply) & 1; }
    HD void stop(int why) { h.result = why; h.mode = MDone; }
    HD void stopAll(int why) { par.sync(); if (par.lane() == 0) stop(why); par.sync(); }

    HD int foldMirrors(int base, int n) {
        int m = 0;
        for (int c = 0; c < n; c += P::W) {
            const int i = c + par.lane();
            u32 v = i < n ? g.k.mv[base + i] : 0;
            bool keep = i < n && (v & 32767) <= mirCode(v);
            par.sync();
            u32 bits = par.ballot(keep);
            if (keep) g.k.mv[base + m + popc(bits & ((1u << par.lane()) - 1))] = v;
            m += popc(bits);
            par.sync();
        }
        return m;
    }

    HD void enter() {
        TICK0;
        const int ply = h.ply, side = sideAt(ply), base = h.top;
        const bool atk = side == Atk;
        if (ply >= MaxPly) { stopAll(RDepth); return; }
        if (h.nodes >= h.limit) { stopAll(RNodes); return; }
        const int pass = this->pass();
        if (pass == Tactical && h.nodes + 1 == h.assess && mx32(h.maxPly, ply) < 45) {
            par.sync();
            if (par.lane() == 0) { ++h.nodes; if (ply > h.maxPly) h.maxPly = ply; }
            stopAll(RWide);
            return;
        }
        const u64 key = atk ? h.b.key : h.b.key ^ SideKey;
        const u32 hd = h.b.hand[Atk];
        u32 need = 0;
        B3 flights = zero3(), ctl = zero3();
        int n = atk ? checks(base) : evasions(base, need, ctl);
        if (n > MaxGen || base + n > Arena) { stopAll(RArena); return; }
        if (atk && h.sym) n = foldMirrors(base, n);
        TICK(atk ? 0 : 1);
        par.sync();
        if (par.lane() == 0) {
            Frame& f = g.fr[ply];
            f.key = key; f.hand = hd; f.id = ++h.nextId; f.thp = h.thp; f.thd = h.thd;
            f.begin = h.nodes; f.need = need; f.base = base; f.n = n; f.choice = -1; f.sym = h.sym;
            f.context = 0; f.preferred = -1; f.area = ctl; f.move = 0;
            ++h.nodes;
            if (ply > h.maxPly) h.maxPly = ply;
            ++h.path[key & 255];
            h.top = base + n;
            h.mode = MSelect;
        }
        par.sync();
        if (atk && n > 1) {
            if (n >= 4) flights = andn(andn(T.step[0][4][h.b.king], h.b.side[Def]), control(listSquares(h.b.side[Atk])));
            TICK(2);
            const int m = mateOne(base, n, flights);
            TICK(3);
            if (m >= 0) {
                if (par.lane() == 0) {
                    const u32 mv = g.k.mv[base + m];
                    const u32 nd = need_for_blocks(T, After(h.b, mv), hand_after(h.b, Atk, mv), h.b.hand[Def]);
                    h.ret = vWin(required_before(nd, mv), 1, mv & 32767);
                    h.mode = MReturn;
                }
                par.sync();
                return;
            }
        }
        const int k = h.b.king;
        u32 suggestion = 0;
        if (atk && pass != Direct) {
            if (par.lane() == 0) {
                Frame& f = g.fr[ply];
                f.area = flights;
                if (pass == Tactical ? ply >= 12 : n > 1) {
                    f.context = pass == Tactical ? lineIndex(ply, k) : localIndex(k, flights);
                    const u64 e = g.hints.slots[f.context >> (pass == Tactical ? 48 : 47)];
                    f.pad = (e & ~(u64)65535) == (f.context << 16) ? (u32)(e & 65535) : 0;
                } else f.pad = 0;
            }
            par.sync();
            suggestion = g.fr[ply].pad;
        }
        // Look up every child. The first that settles the node ends it.
        u32 preferred = ~0u;
        for (int c = 0; c < n; c += P::W) {
            const int i = c + par.lane();
            bool hit = false, pref = false;
            if (i < n) {
                const u32 m = g.k.mv[base + i];
                const u32 ch = atk ? hand_after(h.b, Atk, m) : hd;
                u64 ck = key_after(T, h.b, side, m);
                if (atk) ck ^= SideKey;
                Val v = vEst(1, 1, ch);
                probe(ck, ch, ply + 1, v, ply - 1);
                hit = atk ? !v.pn : !v.dn;
                u32 ord = 0;
                if (v.pn && v.dn) {
                    if (pass == Main && ch) openEstimate(estimate_key(ck, ch), ch, v);
                    const int t = mTo(m);
                    int dx = fileOf(t) - fileOf(k), dy = rankOf(t) - rankOf(k);
                    if (dx < 0) dx = -dx;
                    if (dy < 0) dy = -dy;
                    const int dist = dx > dy ? dx : dy;
                    int pr = mCap(m) ? 20 : 0, cost = 0;
                    u32 prev = 0;
                    if (atk) {
                        pr += 4 * mProm(m) - dist;
                        const int gap = mAfter(m) == Knight ? 0 : dist > 1 ? dist - 1 : 0;
                        bool hang = false;
                        if (dist == 1 && !mCap(m) && (!v.best || pass == Main)) {
                            if (any(flights) && mDrop(m)) hang = has(flights, t);
                            else {
                                B3 fb = mDrop(m) ? zero3() : sqb(mFrom(m));
                                hang = !any(andn(attackers(T, Now(h.b), t, Atk, andn(andn(h.b.occ, sqb(k)), fb)), fb));
                            }
                        }
                        if (pass == Tactical) {
                            if (!v.best) v.pn = 1 + (mCap(m) || mProm(m) ? 0 : gap) + 3 * hang;
                            if (n > 1 && (m & 32767) == suggestion && v.pn <= 8) { pr += 48; pref = !v.best; }
                        } else {
                            cost = pass == Main ? 2 * gap + 8 * hang : 3 * gap;
                            if (!v.best) {
                                const int open = cnt(uncovered(flights, m));
                                v.pn = 1 + gap + 2 * open + 4 * hang;
                                if (pass == Main && n > 1) {
                                    const int r = rating(g.hints.history[family(Atk, n, m, open)]);
                                    pr += 3 * r / 2;
                                    if (-r / 2 > 0) v.pn += -r / 2;
                                }
                            }
                            v.pn = mn(Inf - 1, v.pn + cost);
                            if (pass == Main && !v.best && (m & 32767) == suggestion) { pref = true; pr += 64; v.pn = 1; cost = 0; }
                        }
                        // A move without promotion waits for the one with it.
                        if (pass == Main && n > 1 && i && !mProm(m)) {
                            const int p = mBefore(m);
                            if ((p == Bishop || p == Rook || p == Pawn || (p == Lance && rankOf(t) == 1)) &&
                                (g.k.mv[base + i - 1] & 32767) == ((m & 32767) | 1u << 14)) prev = (u32)i;
                        }
                    } else {
                        pr += (mBefore(m) == King ? 8 : 0) - (mDrop(m) ? 1 : 0);
                        if (!v.best) {
                            const int open = mBefore(m) == King ? flightCount(t, ctl) : dist;
                            if (mBefore(m) == King) v.pn = open > 1 ? open : 1;
                            if (pass == Main && n > 1) {
                                const int r = rating(g.hints.history[family(Def, n, m, open)]);
                                pr += 3 * r / 2;
                                if (-r / 2 > 0) v.dn += -r / 2;
                            }
                        }
                        // The queue of a drop, one more than its number. Turned into the drop before it below.
                        if (pass == Main && n > 1 && mDrop(m))
                            prev = 1 + (any(andn(attackers(T, Now(h.b), t, Def, h.b.occ), sqb(k))) ? dist : 0);
                    }
                    ord = (u32)(pr + 128) + ((u32)cost << 8) + (prev << 16);
                }
                putKid(base + i, v, ord);
            }
            const u32 bits = par.ballot(hit);
            if (bits) {
                par.sync();
                if (par.lane() == 0) settle(ply, side, c + ctz(bits));
                par.sync();
                return;
            }
            if (pass != Direct) { const u32 pb = par.ballot(pref); if (pb) preferred = c + msb(pb); }
        }
        par.sync();
        if (pass != Direct && par.lane() == 0) {
            if (preferred != ~0u) g.fr[ply].preferred = (int)preferred;
            if (pass == Main && !atk && n > 1) {
                u32 last[10];
                for (int i = 0; i < 10; ++i) last[i] = 0;
                for (int i = 0; i < n; ++i) {
                    const u32 o = g.k.ord[base + i], q = o >> 16;
                    if (!q) continue;
                    g.k.ord[base + i] = (o & 65535) | last[q] << 16;
                    last[q] = (u32)i + 1;
                }
            }
        }
        TICK(4);
        par.sync();
    }
    // The estimates of the main pass depend on both hands and have their own places.
    HD void openEstimate(u64 key, u32 hand, Val& v) const {
        if (!alive(key)) return;
        const Bucket& bk = tt[key & mask];
        for (int i = 0; i < 4; ++i) {
            const Slot e = bk.get(i);
            if (!e.tag) return;
            if (((e.tag ^ key) & ~IdxBits) || slotType(e) != TOpen || slotHand(e) != hand) continue;
            v = readSlot(e);
            return;
        }
    }
    HD u64 lineIndex(int ply, int king) const {
        u64 q = (u64)king + 1;
        for (int i = 0; i < 12; i += 2) q = q * 1000033 + (g.fr[ply - 12 + i].move & 32767);
        return q * 0x1e0507792d555565ULL ^ ((q >> 2) * 0x3d52b541e372c351ULL);
    }
    HD u64 localIndex(int king, B3 fl) const {
        u64 q = ((u64)king + 1) ^ ((u64)fl.a | (u64)fl.b << 32) ^ ((u64)fl.c * 0xc124bd34d8f95149ULL);
        B3 men = h.b.occ & T.near2[king];
        while (any(men)) { const int s = pop(men); q ^= T.zob[h.b.cell[s]][s]; }
        return (q ^ (q >> 31)) * 0x9745d6236f65b24fULL;
    }
    HD int flightCount(int t, B3 ctl) const {
        B3 dest = andn(T.step[0][4][t], h.b.side[Def]);
        int n = cnt(andn(dest, ctl));
        const int c = h.b.cell[t];
        if (!c) return n;
        dest = dest & rangeFull(T, c >> 4, c & 15, t) & ctl;
        const B3 occ = andn(h.b.occ, sqb(h.b.king));
        while (any(dest)) if (!any(andn(attackers(T, Now(h.b), pop(dest), Atk, occ), sqb(t)))) ++n;
        return n;
    }
    HD B3 uncovered(B3 fl, u32 m) const {
        if (!any(fl)) return fl;
        B3 left = andn(fl, rangeFull(T, Atk, mAfter(m), mTo(m)));
        if (!mDrop(m)) left = andn(andn(left, rookRays(T, mFrom(m))), bishopRays(T, mFrom(m)));
        return left;
    }
    // Board::mate_one: the first check in the list that mates.
    HD int mateOne(int base, int n, B3 flights) {
        int nc = 0;
        const u32 dh = h.b.hand[Def];
        const bool blockers = (dh & (hfield(Silver) | hfield(Gold) | hfield(Bishop) | hfield(Rook))) != 0;
        const int k = h.b.king;
        for (int c = 0; c < n; c += P::W) {
            const int i = c + par.lane();
            bool ok = false;
            if (i < n) {
                const u32 m = g.k.mv[base + i];
                ok = (h.pawnMate || !(mDrop(m) && mBefore(m) == Pawn)) && !any(uncovered(flights, m));
                // A distant single check can be blocked by any of these drops.
                if (ok && blockers && T.dirOf[k][mTo(m)] != 8 && !has(T.step[0][4][k], mTo(m)) &&
                    (mDrop(m) || T.dirOf[k][mFrom(m)] == 8)) ok = false;
            }
            const u32 bits = par.ballot(ok);
            if (ok) h.cand[nc + popc(bits & ((1u << par.lane()) - 1))] = (u16)i;
            nc += popc(bits);
        }
        par.sync();
        if (P::W == 32) {   // most often one or two checks are left: four at a time, a lane for each square around the king
            for (int c = 0; c < nc; c += 4) {
                const int i = c + (par.lane() >> 3), d = par.lane() & 7, j = par.lane();
                bool free = false;
                if (i < nc && any(T.ray[d][k])) {
                    const int t = k + dstep(d);
                    const After v(h.b, g.k.mv[base + h.cand[i]]);
                    free = !has(v.own(Def), t) && !any(attackers(T, v, t, Atk, andn(v.occ(), sqb(k))));
                }
                const u32 open = par.ballot(free);
                const bool ok = j < 4 && c + j < nc && !((open >> (8 * j)) & 255) && mated(T, After(h.b, g.k.mv[base + h.cand[c + j]]), dh, true);
                const u32 bits = par.ballot(ok);
                if (bits) return h.cand[c + ctz(bits)];
            }
            return -1;
        }
        for (int c = 0; c < nc; c += P::W) {
            const int i = c + par.lane();
            const bool ok = i < nc && mated(T, After(h.b, g.k.mv[base + h.cand[i]]), dh);
            const u32 bits = par.ballot(ok);
            if (bits) return h.cand[c + ctz(bits)];
        }
        return -1;
    }
    HD void putKid(int i, const Val& v, u32 ord) {
        g.k.pn[i] = v.pn; g.k.dn[i] = v.dn; g.k.hand[i] = v.hand;
        g.k.lb[i] = (u32)v.best | (u32)v.len << 16;
        g.k.dep[i] = (u32)v.lo | (u32)v.hi << 16;
        g.k.ord[i] = ord;
    }
    HD Val getKid(int i) const {
        Val v; const u32 d = g.k.dep[i], l = g.k.lb[i];
        v.pn = g.k.pn[i]; v.dn = g.k.dn[i]; v.hand = g.k.hand[i];
        v.best = (u16)l; v.len = (u16)(l >> 16); v.lo = (u16)d; v.hi = (u16)(d >> 16);
        return v;
    }
    HD static void discharge(Val& v, int ply) {
        if (v.lo >= ply) { v.lo = NoRep; v.hi = 0; }
        else if (v.hi >= ply) v.hi = (u16)(ply - 1);
    }
    // one_child: one child decides the node (lane 0).
    HD void settle(int ply, int side, int i) {
        const Frame& f = g.fr[ply];
        const u32 m = g.k.mv[f.base + i];
        Val v = getKid(f.base + i);
        v.best = (u16)(m & 32767);
        if (side == Atk) {
            v.hand = required_before(v.hand, m);
            if (v.len < 65534) ++v.len;
        } else {
            u32 pool = h.b.hand[Atk] + h.b.hand[Def];
            if (mDrop(m)) pool -= hunit(mBefore(m));
            v.hand = hand_min(pool, v.hand);
            discharge(v, ply);
        }
        h.ret = v;
        h.mode = MReturn;
    }

    HD void select() {
        TICK0;
        const int ply = h.ply, side = sideAt(ply);
        const bool atk = side == Atk;
        const int base = g.fr[ply].base, n = g.fr[ply].n;
        // Nothing behind the first open drop is visible.
        u32 firstDrop = ~0u;
        const int pass = this->pass();
        // Only a proved win can end an attacking node without a look at the other checks.
        const int follow = pass == Direct ? -1 : g.fr[ply].preferred;
        if (!atk && pass != Main)
            for (int c = 0; c < n; c += P::W) {
                const int i = c + par.lane();
                const u32 bits = par.ballot(i < n && g.k.pn[base + i] && mDrop(g.k.mv[base + i]));
                if (bits) { firstDrop = c + ctz(bits); break; }
            }
        Pick p; p.best = p.second = Inf; p.chosen = p.rank = 0; p.idx = ~0u; p.largest = p.sum = p.active = 0;
        Pick drop = p;
        for (int i = follow < 0 ? par.lane() : follow; i < n; i += follow < 0 ? P::W : n) {
            const u32 a = atk ? g.k.pn[base + i] : g.k.dn[base + i], d = atk ? g.k.dn[base + i] : g.k.pn[base + i];
            if (!d || (!atk && (u32)i > firstDrop)) continue;
            if (pass == Main) {
                const u32 prev = follow < 0 ? g.k.ord[base + i] >> 16 : 0;
                if (prev && g.k.pn[base + prev - 1] && g.k.dn[base + prev - 1]) continue;
            }
            Pick q; q.best = a; q.second = Inf; q.chosen = d; q.rank = g.k.ord[base + i] & 255; q.idx = i;
            const u32 part = pass == Main ? smooth_cost(side, d, a) : pass == Tactical ? 1 : share(d);
            q.largest = pass == Main ? d - part : d; q.sum = part; q.active = 1;
            // With one board reply left the tactical pass tries that one before the drop.
            if (pass == Tactical && (u32)i == firstDrop) { drop = q; continue; }
            p = join(p, q);
        }
        if (P::W > 1 && follow < 0) reduce(p, n);
        if (pass == Tactical && firstDrop != ~0u) {
            if (P::W > 1) share0(drop, firstDrop % P::W);
            if (p.active != 1) p = join(p, drop);
        }
        par.sync();
        if (!p.active) { allChildren(ply, side, base, n); return; }
        if (par.lane() == 0) {
            Frame& f = g.fr[ply];
            const u32 total = mn(Inf - 1, p.largest + (pass == Main ? p.sum : pass == Tactical ? p.active - 1 : p.sum - share(p.largest)));
            const u32 thMin = atk ? f.thp : f.thd, thSum = atk ? f.thd : f.thp;
            const u32 mv = g.k.mv[base + p.idx];
            if (p.best >= thMin || total >= thSum) {
                h.ret = vEst(atk ? p.best : total, atk ? total : p.best, h.b.hand[Atk]);
                h.ret.best = (u16)(mv & 32767);
                h.mode = MReturn;
            } else {
                u32 cut = mn(thMin, p.second + (p.second >> 2) + 1), cue;
                if (pass == Main) {
                    const u32 margin = (u32)((u64)(atk ? 400 : 100) * p.best / (p.best + total));
                    const u64 next = p.second + (u64)p.second * margin / 100 + 1;
                    cut = next < thMin ? (u32)next : thMin;
                    if (follow >= 0) cut = mn(cut, 5);
                    cue = smooth_bound(side, thSum, total, p.largest, p.chosen, p.best);
                } else if (pass == Tactical) cue = thSum == Inf ? Inf : thSum - (p.active - 1);
                else cue = sum_bound(thSum, total, p.largest, p.chosen);
                if (cut < Inf) cut -= (g.k.ord[base + p.idx] >> 8) & 255;
                f.choice = (int)p.idx;
                f.preferred = -1;
                f.move = mv;
                h.sym = f.sym && (mv & 32767) == mirCode(mv);
                play(T, h.b, side, mv);
                h.thp = atk ? cut : cue;
                h.thd = atk ? cue : cut;
                ++h.ply;
                h.mode = MEnter;
            }
        }
        par.sync();
        TICK(5);
    }
    HD void share0(Pick& p, int from) const {  // the value of one lane for all
#ifdef __CUDA_ARCH__
        p.best = __shfl_sync(~0u, p.best, from); p.second = __shfl_sync(~0u, p.second, from);
        p.chosen = __shfl_sync(~0u, p.chosen, from); p.rank = __shfl_sync(~0u, p.rank, from);
        p.idx = __shfl_sync(~0u, p.idx, from); p.largest = __shfl_sync(~0u, p.largest, from);
        p.sum = __shfl_sync(~0u, p.sum, from); p.active = __shfl_sync(~0u, p.active, from);
#endif
    }
    HD void reduce(Pick& p, int n) const {
#ifdef __CUDA_ARCH__
        // Every lane ends with the result over the first 2^j lanes that hold children.
        for (int o = 1; o < 32 && o < n; o <<= 1) {
            Pick q;
            q.best = __shfl_xor_sync(~0u, p.best, o); q.second = __shfl_xor_sync(~0u, p.second, o);
            q.chosen = __shfl_xor_sync(~0u, p.chosen, o); q.rank = __shfl_xor_sync(~0u, p.rank, o);
            q.idx = __shfl_xor_sync(~0u, p.idx, o); q.largest = __shfl_xor_sync(~0u, p.largest, o);
            q.sum = __shfl_xor_sync(~0u, p.sum, o); q.active = __shfl_xor_sync(~0u, p.active, o);
            p = join(p, q);
        }
        p.active = __shfl_sync(~0u, p.active, 0);   // lane 0 uses the rest
#endif
    }
    // all_children: every child is settled against the side to move.
    HD void allChildren(int ply, int side, int base, int n) {
        if (par.lane() == 0) {
            Val r;
            if (side == Atk) {
                u32 a = h.b.hand[Atk], mx = a + h.b.hand[Def];
                for (int p = Pawn; p <= Rook; ++p) if (!(a & hfield(p))) mx &= ~hfield(p);
                r = vLose(mx);
                for (int i = 0; i < n; ++i) {
                    const Val c = getKid(base + i);
                    r.hand = hand_min(r.hand, required_before(c.hand, g.k.mv[base + i]));
                    if (c.lo < r.lo) r.lo = c.lo;
                    if (c.hi > r.hi) r.hi = c.hi;
                }
                discharge(r, ply);
            } else {
                r = vWin(g.fr[ply].need, 0, 0);
                for (int i = 0; i < n; ++i) {
                    const Val c = getKid(base + i);
                    r.hand = hand_max(r.hand, c.hand);
                    if (c.len >= r.len || !r.best) { r.len = (u16)mn(c.len + 1u, 65534u); r.best = (u16)(g.k.mv[base + i] & 32767); }
                }
            }
            h.ret = r;
            h.mode = MReturn;
        }
        par.sync();
    }

    // The node at h.ply has the value h.ret. Store it and go back to its parent.
    HD void giveBack() {
        TICK0;
        if (par.lane() == 0) giveBack0();
        par.sync();
        TICK(6);
    }
    HD void giveBack0() {
        const int ply = h.ply;
        const Frame& f = g.fr[ply];
        Val v = h.ret;
        --h.path[f.key & 255];
        if (!Direct1 && f.context && !v.pn) g.hints.slots[f.context >> (pass() == Tactical ? 48 : 47)] = (f.context << 16) | v.best;
        save(pass() == Main && v.pn && v.dn ? estimate_key(f.key, v.hand) : f.key, v, ply, h.nodes - f.begin);
        h.top = f.base;
        if (h.result != RNone) { h.mode = MDone; return; }
        if (ply == 0) { stop(!v.pn ? RMate : !v.dn ? RNoMate : ROpen); return; }
        const int up = ply - 1, side = sideAt(up);
        const Frame& q = g.fr[up];
        const int i = q.base + q.choice;
        const u32 m = g.k.mv[i], ord = g.k.ord[i];
        undo(T, h.b, side, m);
        h.ply = up;
        if (pass() == Main && q.n > 1 && (!v.pn || !v.dn)) {
            int dx = fileOf(mTo(m)) - fileOf(h.b.king), dy = rankOf(mTo(m)) - rankOf(h.b.king);
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            const int open = side == Atk ? cnt(uncovered(q.area, m)) : mBefore(m) == King ? flightCount(mTo(m), q.area) : dx > dy ? dx : dy;
            u32& e = g.hints.history[family(side, q.n, m, open)];
            u32 wins = e & 65535, visits = e >> 16;
            if (visits >= 1024) { visits >>= 1; wins >>= 1; }
            wins += side == Atk ? !v.pn : !v.dn;
            e = wins | (visits + 1) << 16;
        }
        if (v.pn && v.dn) v.pn = mn(Inf - 1, v.pn + ((ord >> 8) & 255));
        putKid(i, v, ord);
        h.mode = MSelect;
        if (side == Def && !v.pn && mDrop(m) && (v.best & 127) == mTo(m)) {
            // A checking recapture that wins without using the captured piece
            // covers all other drops here.
            const int src = (v.best >> 7) & 127;
            const u32 take = mvBoard(src, mTo(m), h.b.cell[src] & 15, 0, (v.best >> 14) & 1);
            Val c = vEst(1, 1, 0);
            if (probe(key_after(T, h.b, Atk, take) ^ SideKey, h.b.hand[Atk], ply, c, up) && !c.pn) {
                const Val w = vWin(c.hand, c.len + 1u, take & 32767);
                for (int j = i + 1; j < q.base + q.n; ++j) {
                    const u32 d = g.k.mv[j];
                    if (!mDrop(d) || mTo(d) != mTo(m) || !g.k.pn[j]) continue;
                    putKid(j, w, g.k.ord[j]);
                    save(key_after(T, h.b, Def, d), w, ply, 1);
                }
                if (h.result != RNone) { h.mode = MDone; return; }
            }
        }
        if (side == Atk ? !v.pn : !v.dn) settle(up, side, q.choice);
    }

    HD void stepOnce() {
        const int m = h.mode;
        par.sync();  // every lane has read the mode before lane 0 changes it
        if (m == MEnter) enter();
        else if (m == MSelect) select();
        else if (m == MReturn) giveBack();
    }
};

// ---------------------------------------------------------------- input
// Returns 0 if the figure can be searched, else a reason. The same tests as
// Board::parse and Board::validate, and no attacking king.
inline const char* parseSfen(const Tables& T, const char* s, Bd& b, int& turn) {
    memset(&b, 0, sizeof b);
    b.king = -1;
    int x = 8, y = 0, seen[9] = {0}, pawns[2][9] = {{0}};
    bool pr = false;
    static const char* L = "PLNSGBRK";
    auto end = [](char c) { return !c || c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    auto skip = [&] { while (*s && end(*s)) ++s; };
    auto piece = [&](char c) { const char* q = c ? strchr(L, c >= 'a' ? c - 32 : c) : 0; return q ? (int)(q - L) + 1 : 0; };
    skip();
    for (; !end(*s); ++s) {
        if (*s == '/') { if (pr || x != -1 || y == 8) return "bad rank"; x = 8; ++y; continue; }
        if (*s == '+') { if (pr) return "bad board"; pr = true; continue; }
        if (*s >= '1' && *s <= '9') { if (pr) return "bad board"; x -= *s - '0'; continue; }
        int p = piece(*s);
        const int side = *s >= 'a' ? Def : Atk;
        if (!p || x < 0 || (pr && (p == Gold || p == King))) return "bad board";
        if (p == King) { if (side == Atk) return "attacking king"; if (b.king >= 0) return "two kings"; }
        else if (++seen[p] > stockOf(p)) return "too many pieces";
        if (!pr) {
            const int left = side == Atk ? y : 8 - y;  // ranks ahead
            if ((p == Pawn || p == Lance) ? left < 1 : p == Knight && left < 2) return "piece without a move";
            if (p == Pawn && ++pawns[side][x] > 1) return "two pawns on a file";
        } else p += 8;
        const int sq = y * 9 + x--;
        toggle(T, b, side, p, sq);
        b.cell[sq] = (u8)(side * 16 + p);
        if (p == King) b.king = sq;
        pr = false;
    }
    if (pr || x != -1 || y != 8) return "bad board";
    if (b.king < 0) return "no king";
    skip();
    if ((*s != 'w' && *s != 'b') || !end(s[1])) return "bad turn";
    turn = *s == 'w' ? Def : Atk;
    ++s;
    skip();
    if (!*s) return "no hand";
    if (*s == '-' && end(s[1])) ++s;
    else {
        int n = 0;
        for (; !end(*s); ++s) {
            if (*s >= '0' && *s <= '9') { n = n * 10 + *s - '0'; if (n <= 0 || n > 18) return "bad hand"; continue; }
            const int p = piece(*s);
            if (!n) n = 1;
            if (!p || p == King || (seen[p] += n) > stockOf(p)) return "bad hand";
            b.hand[*s >= 'a' ? Def : Atk] += n * hunit(p);
            n = 0;
        }
        if (n) return "bad hand";
    }
    const bool chk = any(attackers(T, Now(b), b.king, Atk, b.occ));
    if (chk != (turn == Def)) return "check does not match the turn";
    return 0;
}
// How many of each piece there are, on the board and in hand. Questions that share a
// table must agree in it, because an entry does not name the hand of the defender.
inline u32 stockSum(const Bd& b) {
    u32 n = b.hand[Atk] + b.hand[Def];
    for (int i = 0; i < 81; ++i) { const int p = b.cell[i] & 15; if (p && p != King) n += hunit(p > King ? p - 8 : p); }
    return n;
}
