// toki-gpu: does the attacker mate? One search per warp, 32 lanes share the work on the
// children of a node. The program needs no other solver and no other process: JSON lines
// in, JSON lines out, with the fields of toki-batch (id, sfen -> id, verdict, state, nodes).
//
//   toki-gpu [nodes=N] [rounds=300,90000] [hash=MIB | buckets=65536] [ufz=allow] [wps=16] [group_nodes=N]
//            [quick=1] [slice=MS] [in=FILE] [out=FILE]
//
// nodes: budget of a question. wps: searches per SM. buckets: size of each table, 64 bytes a
// bucket. New lines are taken up while others are still being searched, and an answer is
// written when it is there, so the order of the answers is not that of the questions.
// Lines next to each other with the same "group" are questions about one figure: they share a
// table, every question gets the budgets of rounds and then nodes in turn, and the first mate
// ends the group (questions not decided by then are "skipped"), as in Session::find_yozume.
// group_nodes=N: a group that has used N nodes without a mate is given up; what is left of it is
// "skipped" too. One group is one search after another, so a long one holds up the end.
// hasYozume=true (or the field): for a mate, is there another solution? yes, no or open; see yozume.h.
// reply: a field for a position with the defender in check. Does this reply leave no mate, and if not which
// one does? k, n, l or o; see replies.h. steps=1000,30000,900000: numbers of nodes it is asked with before
// the limit. asked=true (or the field) also lists the questions behind it.
// yozume_nodes, yozume_max: limit of one question about it, and how many a figure may have.
// quick=1: only the first of Toki's passes, at most 16,384 nodes a question. Questions it leaves open
// that Toki would have settled in the next pass: 1 in 5,000.
// hash, ufz and the fields nodes and ufz of a line are those of toki-batch. Every other option of it is
// refused unless its value asks for nothing (rulef none, post None, yozume false, ...).
// After an empty line the program answers everything before it, then writes an empty line.
// Searches keep their state between launches, so that no launch lasts long (the card also
// drives the display). Lines "number TAB sfen" give "number TAB code TAB nodes TAB depth";
// those with the same number are a group.
#include "search.h"
#include "yozume.h"
#include "replies.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <chrono>
#include <deque>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <map>
#include <algorithm>

struct Fig { Bd b; int turn; u32 nodes; int pawnMate, kind, lo, hi; };   // nodes: limit of this question, 0 for the common one; kind, lo, hi: length.h
struct Res { int result; u32 nodes; int depth; };
struct Group { u32 first, count, round; int policy, table; u32 fresh; };   // policy: 0 for questions as they came in, else as in yozume.h; table: of the figure, if about lengths
static const size_t Together = 16;    // wrong checks of a figure with one table, one after the other
static const u32 OwnBuckets = 4096;   // of the table a figure keeps for its lengths: fixed, since the answers depend on it
struct Work {
    const Tables* T; Fig* figs; Res* res; Group* groups; u8* over; u32* order;   // order: places of the groups in the order they came
    unsigned long long* next; unsigned long long* done;   // running numbers of groups: a long-lived process passes 2^32
    Hot* hot; Slow* slow; Bucket* tt; u32* live; Bucket* own; u32* ownLive;
    u64 count; u32 ring, buckets, limit; int quick; long long cycles; int rounds; u32 budget[8];
};
HD bool undecided(int r) { return r == 0 || (r >= RNodes && r < 9 && r != RContra); }

// The last round goes to the limit of the question.
HD u32 budgetOf(const Work& w, const Group& g, const Fig& f, int round) { return g.policy ? f.nodes : !f.nodes ? w.budget[round] : round == w.rounds - 1 ? f.nodes : mn(f.nodes, w.budget[round]); }

// Lane 0: the next question for this search. False if there is none now.
__device__ bool nextItem(const Work& w, Hot& h) {
    for (;;) {
        if (h.group >= 0) {
            const Group& g = w.groups[h.group];
            const int last = h.item < 0 ? 0 : w.res[g.first + h.item].result, rounds = g.policy ? 1 : w.rounds;
            bool over = g.policy == Yozume::Every ? false : g.policy == Yozume::UntilOpen ? last && last != RMate && last != RNoMate : last == RMate || (!g.policy && h.spent >= w.limit);
            while (!over) {
                if (++h.item >= (int)g.count) {
                    h.item = -1;
                    if (++h.round >= rounds) over = true;
                    continue;
                }
                // A question with a small limit of its own is not asked again with a larger one.
                const u32 own = w.figs[g.first + h.item].nodes;
                if (!g.policy && own && g.round != (u32)h.round && h.round > 0 && w.budget[h.round - 1] >= own) continue;
                if (undecided(w.res[g.first + h.item].result)) return true;
            }
            w.over[h.group] = 1;
            atomicAdd(w.done, 1ull);
            h.group = -1;
        }
        const u64 q = atomicAdd(w.next, 1ull);  // the host puts it back to count if too high
        if (q >= w.count) return false;
        h.group = (int)w.order[q % w.ring];
        h.item = -1;
        h.spent = 0;
        h.round = (int)w.groups[h.group].round;
        h.query = -2;  // a new table
    }
}

// First: only the first pass (quick=1). Light: all passes, with a copy of the search for the first one.
// That is the fastest way for questions that end in it; with many long ones the second copy costs more.
// Every: also questions about the length (length.h), only used once there are any.
enum { First = 0, Light = 1, Full = 2, Every = 3 };
// A question about a length works with the table of its figure.
template<class P, class S> __device__ __forceinline__ Search<P, true> lengthSearch(const Work& w, Hot& h, S& s, P par) {
    const size_t t = (size_t)w.groups[h.group].table;
    return Search<P, true>(s.T, h, s.g, w.own + t * OwnBuckets, w.ownLive + t * (OwnBuckets / 32), OwnBuckets - 1, par);
}
template<class P, int Kind> __device__ __forceinline__ void runSlot(const Work& w, Hot& h, int slot, P par) {
    Search<P, Kind == First> s(*w.T, h, w.slow[slot], w.tt + (size_t)slot * w.buckets, w.live + (size_t)slot * (w.buckets / 32), w.buckets - 1, par);
    const long long t0 = clock64();
    const u32* src = (const u32*)&w.hot[slot]; u32* dst = (u32*)&h;
    for (u32 i = par.lane(); i < sizeof(Hot) / 4; i += P::W) dst[i] = src[i];
    par.sync();
    for (;;) {
        if (h.mode == MDone) {
            const int p = Kind != First && !w.quick && h.query >= 0 && !(Kind == Every && h.kind) ? s.nextPass() : -1;
            par.sync();
            if (p >= 0) {
                if (par.lane() == 0) h.b = w.figs[w.groups[h.group].first + h.item].b;
                par.sync();
                s.startPass(p);
                continue;
            }
            if (par.lane() == 0) {
                if (h.query >= 0) {
                    Res& r = w.res[w.groups[h.group].first + h.item];
                    r.result = h.result; r.nodes += h.nodes; h.spent += h.nodes;
                    if (h.maxPly > r.depth) r.depth = h.maxPly;
                }
                const bool more = nextItem(w, h);
                if (more) { const Fig& f = w.figs[w.groups[h.group].first + h.item]; h.b = f.b; h.turn = f.turn; h.pawnMate = f.pawnMate; h.kind = f.kind; h.qlo = f.lo; h.qhi = f.hi; h.budget = budgetOf(w, w.groups[h.group], f, h.round); }
                else h.query = -1;
            }
            par.sync();
            const int q = h.query;
            par.sync();
            if (q == -1) break;
            if (q == -2) {
                if (Kind == Every && h.kind) { if (w.groups[h.group].fresh) lengthSearch(w, h, s, par).fresh(); }
                else s.fresh();
            }
            if (par.lane() == 0) h.query = 0;
            par.sync();
            if (Kind == Every && h.kind) { Search<P, true> x = lengthSearch(w, h, s, par); Length<P>(x).begin(); }
            else s.begin();
        }
        if (Kind == Every && h.kind) {
            Search<P, true> x = lengthSearch(w, h, s, par);
            Length<P> l(x);
            for (int i = 0; i < 16 && h.mode != MDone; ++i) l.stepOnce();
        } else
        if (Kind == Light && h.pass == Direct) {
            Search<P, true> x(s.T, h, s.g, s.tt, s.live, s.mask, par);
            for (int i = 0; i < 16 && h.mode != MDone; ++i) x.stepOnce();
        } else for (int i = 0; i < 16 && h.mode != MDone; ++i) s.stepOnce();
        if (par.ballot(par.lane() == 0 && clock64() - t0 > w.cycles)) break;  // all leave together
    }
    par.sync();
    u32* back = (u32*)&w.hot[slot]; const u32* from = (const u32*)&h;
    for (u32 i = par.lane(); i < sizeof(Hot) / 4; i += P::W) back[i] = from[i];
}
// The bounds let the compiler use as many registers as leave room for 16 warps on an SM.
template<int WPB, int Kind> __global__ __launch_bounds__(WPB * 32, 16 / WPB) void kernel(Work w) {
    __shared__ Hot hot[WPB];
    const int k = threadIdx.x >> 5;
    Warp p; p.l = threadIdx.x & 31;
    runSlot<Warp, Kind>(w, hot[k], blockIdx.x * WPB + k, p);
}

// Takes new groups and their questions to their places.
struct Fresh { const Fig* figs; const u32* figAt; u32 figs_; const Group* groups; const u32* groupAt; u32 groups_; u64 start; };
__global__ void place(Work w, Fresh n) {
    const u32 i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n.figs_) { const u32 at = n.figAt[i] & 0x7fffffffu; w.figs[at] = n.figs[i]; Res r; r.result = n.figAt[i] >> 31 ? 9 : 0; r.nodes = 0; r.depth = 0; w.res[at] = r; }
    if (i < n.groups_) { const u32 at = n.groupAt[i]; w.groups[at] = n.groups[i]; w.over[at] = 0; w.order[(n.start + i) % w.ring] = at; }
}
// Pieces of 0 .. size - 1, each a power of two long. A free piece joins its other half.
struct Pieces {
    std::vector<std::vector<u32>> free; std::vector<u8> at; int top;   // at: 1 + order of the free piece that begins there
    explicit Pieces(u32 size) : at(size, 0), top(0) { while ((1u << top) < size) ++top; free.resize(top + 1); add(0, top); }
    static int order(u32 n) { int k = 0; while ((1u << k) < n) ++k; return k; }
    void add(u32 p, int k) { free[k].push_back(p); at[p] = (u8)(k + 1); }
    bool take(u32 n, u32& p) {
        const int want = order(n);
        for (int k = want; k <= top; ++k) while (!free[k].empty()) {
            p = free[k].back(); free[k].pop_back();
            if (at[p] != k + 1) continue;   // has been joined since
            at[p] = 0;
            while (k > want) { --k; add(p + (1u << k), k); }
            return true;
        }
        return false;
    }
    void give(u32 p, u32 n) {
        int k = order(n);
        for (; k < top && at[p ^ (1u << k)] == k + 1; ++k) { at[p ^ (1u << k)] = 0; p &= ~(1u << k); }
        add(p, k);
    }
};

#ifndef COMMIT
#define COMMIT "unknown"
#endif
#define CK(x) do { cudaError_t e_ = (x); if (e_ != cudaSuccess) { fprintf(stderr, "CUDA: %s at line %d\n", cudaGetErrorString(e_), __LINE__); exit(3); } } while (0)

static const int WPB = 4;
static cudaDeviceProp pr;
static Tables T;

static const u32 MaxNodes = (1u << 28) - 1;
static bool number(const std::string& v, u32 low, u32 high, u32& to) {
    if (v.empty() || v.size() > 10 || v.find_first_not_of("0123456789") != v.npos) return false;
    const unsigned long long n = strtoull(v.c_str(), 0, 10);
    if (n < low || n > high) return false;
    to = (u32)n; return true;
}
// The fields of a flat JSON object as raw text. False if it is anything else.
static bool fields(const std::string& l, std::vector<std::pair<std::string, std::string>>& to) {
    size_t i = 0;
    auto space = [&] { while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) ++i; };
    auto text = [&](std::string& t) {
        const size_t a = i;
        if (i >= l.size() || l[i] != '"') return false;
        for (++i; i < l.size() && l[i] != '"'; ++i) if (l[i] == '\\') ++i;
        if (i >= l.size()) return false;
        t = l.substr(a, ++i - a); return true;
    };
    space(); if (i >= l.size() || l[i++] != '{') return false;
    space(); if (i < l.size() && l[i] == '}') { ++i; space(); return i == l.size(); }
    for (;;) {
        std::string k, v;
        space(); if (!text(k)) return false;
        space(); if (i >= l.size() || l[i++] != ':') return false;
        space();
        if (i < l.size() && l[i] == '"') { if (!text(v)) return false; }
        else {
            const size_t a = i; int deep = 0;   // a list is kept as it is
            for (; i < l.size() && (deep || (l[i] != ',' && l[i] != '}' && l[i] != ' ' && l[i] != '\t')); ++i) {
                if (l[i] == '[') ++deep; else if (l[i] == ']') --deep;
                else if (l[i] == '"') { std::string t; if (!text(t)) return false; --i; }
            }
            v = l.substr(a, i - a);
            if (v.empty()) return false;
        }
        k = k.substr(1, k.size() - 2);
        for (auto& x : to) if (x.first == k) return false;
        to.push_back({k, v});
        space(); if (i >= l.size()) return false;
        if (l[i] == ',') { ++i; continue; }
        if (l[i++] != '}') return false;
        space(); return i == l.size();
    }
}
// Options of toki-batch. Each one is either obeyed or refused, never ignored: "" if it is obeyed.
struct Extra { bool yozume = false, inert = false, screen = false, first = false, length = false, asked = false; int rule = -1, post = -1; };   // rule 1: tsume, post 1: MinLength
static std::string option(const std::string& k, std::string v, Fig& f, Extra& e, bool quick) {
    if (v.size() > 1 && v[0] == '"') v = v.substr(1, v.size() - 2);
    if (k == "nodes") {
        if (!number(v, 1, MaxNodes, f.nodes)) return "bad nodes (from 1 to 268435455)";
        if (quick) f.nodes = mn(f.nodes, QuickProof);
        return "";
    }
    if (k == "ufz") {
        if (v == "allow" || v == "true") f.pawnMate = 1; else if (v == "forbid" || v == "false") f.pawnMate = 0;
        else return "bad ufz (allow, forbid, true or false)";
        return "";
    }
    if (k == "hasYozume" || k == "inert" || k == "screen" || k == "firstFlaw") {
        if (v != "true" && v != "false") return "bad " + k + " (true or false)";
        (k == "hasYozume" ? e.yozume : k == "inert" ? e.inert : k == "screen" ? e.screen : e.first) = v == "true"; return "";
    }
    if (k == "asked") { if (v != "true" && v != "false") return "bad asked (true or false)"; e.asked = v == "true"; return ""; }
    if (k == "rulef") { e.rule = v == "none" || v == "0" ? 0 : v == "tsume" ? 1 : 2; return e.rule < 2 ? "" : "rulef " + v + " is not supported on the GPU"; }
    if (k == "post") { e.post = v == "None" ? 0 : v == "MinLength" ? 1 : 2; return e.post < 2 ? "" : "bad post (None or MinLength)"; }
    for (const char* n : {"listMoves", "region", "yozume", "ufzRoute", "checkLine", "replies",
                          "shortRecapture", "movingBlocks", "surplusTies", "keepTable", "graph"})
        if (k == n) return v == "false" ? "" : k + " is not supported on the GPU";
    for (const char* n : {"moves", "maxlen", "multipv", "regionMax", "checkDepth"}) if (k == n) return k + " is not supported on the GPU";
    return "unknown field " + k;
}
// What only makes sense together.
static std::string together(const Fig& f, Extra& e, bool grouped) {
    if (e.screen) e.yozume = e.inert = e.first = true;
    const bool flaws = e.yozume || e.inert;
    e.length = flaws || e.post == 1;
    if (!e.length) return e.rule == 1 ? "rulef tsume needs post MinLength on the GPU" : "";
    if (!flaws) return e.rule != 1 ? "post MinLength needs rulef tsume on the GPU" : f.pawnMate ? "post MinLength needs ufz forbid on the GPU" : grouped ? "post MinLength cannot be asked in a group" : "";
    if (e.rule == 0 || e.post == 0 || f.pawnMate) return "hasYozume, inert and screen need rulef tsume and post MinLength, without ufz";
    return grouped ? "hasYozume, inert and screen cannot be asked in a group" : "";
}
struct Item { int ask = -1; std::string id; bool json; std::string bad; Fig fig; bool yozume; Extra e; u32 reply = 0, limit = 0; std::unique_ptr<Bd> before; };   // reply: that of the question, before: the position it was played in   // yozume: more than mate or not
struct Job;
static std::string quoted(const std::string& t) {
    std::string r;
    for (char c : t) { if (c == '"' || c == '\\') r += '\\'; r += (unsigned char)c < 32 ? ' ' : c; }
    return r;
}
// The men on these squares as toki-batch lists them: the attacker's first, as the diagram is given.
static std::string men(const Bd& b, B3 at) {
    static const char* name[] = {"", "P", "L", "N", "S", "G", "B", "R", "K", "+P", "+L", "+N", "+S", "", "+B", "+R"};
    std::string r;
    for (int side : {Atk, Def}) for (int y = 0; y < 9; ++y) for (int x = 8; x >= 0; --x) {
        const int s = 9 * y + x, v = b.cell[s];
        if (!has(at, s) || v >> 4 != side) continue;
        r += std::string(r.empty() ? "" : ",") + "{\"square\":\"" + (char)('1' + x) + (char)('a' + y) + "\",\"piece\":\"" + (side == Atk ? "b" : "w") + name[v & 15] + "\"}";
    }
    return "[" + r + "]";
}
// Session::first_flaw
static const char* flaw(const Yozume& y) {
    if (y.amari > 0) return y.amari == Yozume::Main ? "amari" : "finalAmari";
    if (y.known && y.state() == Yozume::Yes) return "yozume";
    if (any(y.idle)) return "inert";
    return !y.known || y.state() == Yozume::Open || !y.idleAsked || any(y.idleOpen) ? "open" : nullptr;
}
struct Batch { std::vector<Item> items; bool grouped, flush; Job* job = nullptr; int policy = 0; };   // one group, or a mark to answer everything
// A figure whose other solutions are looked for: its questions go to the card like any others.
struct Job { Item item; Res root; std::unique_ptr<Yozume> y; std::unique_ptr<Replies> r; unsigned long long nodes = 0; int out = 0, table = -1; bool told = false, begun = false; };

// Reads ahead on its own thread, a limited number of groups.
#ifdef _WIN32
#define GETC _getc_nolock
#else
#define GETC getc_unlocked
#endif
struct Reader {
    // lines: in q. taken: read so far, without the empty ones
    std::mutex m; std::condition_variable cv; std::deque<Batch> q; bool end = false, quick = false, failed = false; size_t lines = 0; unsigned long long taken = 0; int pawnMate = 0; Extra extra; u32 nodes = 0; Yozume::Moves* moves = nullptr;
    void put(Batch&& b) { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return q.size() < 200000 && lines < 400000; }); lines += b.items.size(); q.push_back(std::move(b)); cv.notify_all(); }
    void run(FILE* f) {
        static const size_t Longest = 1 << 16;
        Batch cur; cur.grouped = cur.flush = false; std::string last;
        auto close = [&] { if (!cur.items.empty()) { put(std::move(cur)); cur = Batch(); cur.grouped = cur.flush = false; } last.clear(); };
        // One whole line, at most Longest of it. False at the end.
        bool cut = false, nul = false;
        auto next = [&](std::string& l) {
            l.clear(); cut = nul = false; int c;
            while ((c = GETC(f)) != EOF && c != '\n') { if (!c) nul = true; if (l.size() < Longest) l += (char)c; else cut = true; }
            while (!l.empty() && l.back() == '\r') l.pop_back();
            return c != EOF || !l.empty();
        };
        std::string l;
        while (next(l)) {
            if (l.empty()) { close(); Batch b; b.grouped = false; b.flush = true; put(std::move(b)); continue; }
            ++taken;
            Item x; x.json = l[0] == '{';
            std::string sfen, group, reply; bool asksReply = false;
            memset(&x.fig, 0, sizeof x.fig); x.fig.pawnMate = pawnMate; Extra e = extra;
            if (cut || nul) { x.json = true; x.bad = cut ? "line too long" : "bad json"; }
            else if (x.json) {
                std::vector<std::pair<std::string, std::string>> all;
                if (!fields(l, all)) x.bad = "bad json";
                for (auto& a : all) {
                    if (a.first == "id") { if (a.second[0] == '[') x.bad = "bad id"; else x.id = a.second; }
                    else if (a.first == "group") group = a.second;
                    else if (a.first == "reply") { asksReply = true; if (a.second[0] == '"') reply = a.second.substr(1, a.second.size() - 2); }
                    else if (a.first == "sfen") { if (a.second[0] == '"') sfen = a.second.substr(1, a.second.size() - 2); }
                    else { const std::string why = option(a.first, a.second, x.fig, e, quick); if (x.bad.empty()) x.bad = why; }
                }
                if (x.bad.empty() && sfen.empty()) x.bad = "no sfen";
                if (x.bad.empty()) x.bad = together(x.fig, e, !group.empty());
            } else { size_t t = l.find('\t'); if (t == l.npos) t = l.size() - 1; x.id = group = l.substr(0, t); sfen = l.substr(t + 1); const size_t r = sfen.find('\t'); if (r != sfen.npos) { asksReply = true; reply = sfen.substr(r + 1); sfen.resize(r); } }
            if (x.bad.empty()) if (const char* why = parseSfen(T, sfen.c_str(), x.fig.b, x.fig.turn)) x.bad = why;
            if (asksReply && x.bad.empty()) {
                if (e.length || e.rule == 1 || x.fig.pawnMate || (x.json && !group.empty())) x.bad = "reply cannot be asked with rulef, post, ufz, group or the questions about flaws";
                else if (x.fig.turn != Def) x.bad = "reply needs the defender to move";
                else if (!(x.reply = Replies::find(*moves, x.fig.b, reply.c_str()))) x.bad = "not a legal reply";
                else {   // the first question: after the old reply
                    x.before.reset(new Bd(x.fig.b)); play(T, x.fig.b, Def, x.reply); x.fig.turn = Atk;
                    x.limit = x.fig.nodes ? x.fig.nodes : nodes; x.fig.nodes = x.limit;
                }
            }
            if (asksReply) { group.clear(); e.length = false; }
            x.yozume = e.length; x.e = e;
            if (e.inert && x.bad.empty()) {   // an idle man goes to the defender, whose hand has to be complete
                int men = 0;
                for (int i = 0; i < 81; ++i) men += x.fig.b.cell[i] && (x.fig.b.cell[i] & 15) != King;
                for (int c = 0; c < 2; ++c) for (int k = Pawn; k <= Rook; ++k) men += (int)hnum(x.fig.b.hand[c], k);
                if (men != 38) x.bad = "inert and screen need every man in the diagram: " + std::to_string(38 - men) + " missing, mostly from the defender's hand";
            }
            if (x.yozume && x.bad.empty() && x.fig.turn != Atk) x.bad = "post MinLength needs the attacker to move on the GPU";
            if (x.yozume) group.clear();
            if (group.empty() || group != last || cur.items.size() >= 4096) close();
            if (x.bad.empty()) {   // the first good line of the group tells what the others are compared with
                const Item* a = nullptr;
                for (const Item& y : cur.items) if (y.bad.empty()) { a = &y; break; }
                if (a && (stockSum(x.fig.b) != stockSum(a->fig.b) || x.fig.pawnMate != a->fig.pawnMate)) close();  // not the same figure
            }
            cur.items.push_back(std::move(x)); cur.grouped = !group.empty(); last = group;
            if (group.empty()) close();
        }
        close();
        std::unique_lock<std::mutex> lock(m); failed = ferror(f) != 0; end = true; cv.notify_all();
    }
};

int main(int argc, char** argv) {
    std::string in, out; std::vector<u32> rounds = {300, 90000};
    u32 nodes = 2000000, buckets = 65536, limit = ~0u, ms = 60, wps = 16, one = 0, yNodes = 20000, yMost = 20000; Extra extra; bool quick = false; Fig common; memset(&common, 0, sizeof common);
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i]; const size_t e = a.find('='); const std::string k = a.substr(0, e), v = e == a.npos ? "" : a.substr(e + 1);
        bool ok = true;
        if (k == "nodes") ok = number(v, 1, MaxNodes, nodes);
        else if (k == "rounds" || k == "steps") {
            std::vector<u32>& rounds_ = k == "steps" ? Replies::ladder() : rounds;
            rounds_.clear();
            for (size_t j = 0; ok && j <= v.size();) { const size_t c = std::min(v.find(',', j), v.size()); u32 n = 0; ok = number(v.substr(j, c - j), 1, MaxNodes, n) && (rounds_.empty() || n > rounds_.back()); rounds_.push_back(n); j = c + 1; }
        }
        else if (k == "buckets") ok = number(v, 8192, 1u << 25, buckets) && !(buckets & (buckets - 1));
        else if (k == "hash") { u32 mb = 0; if ((ok = number(v, 1, 2048, mb))) for (buckets = 8192; buckets / 8192 * 2 <= mb; buckets *= 2) {} }   // as large as the table Toki makes of it
        else if (k == "group_nodes") ok = number(v, 1, ~0u, limit);
        else if (k == "quick") { quick = v != "0"; ok = v == "0" || v == "1"; }
        else if (k == "wps") ok = number(v, WPB, 64, wps);
        else if (k == "slice") ok = number(v, 1, 1000, ms);
        else if (k == "threads") ok = number(v, 1, 1, one);
        else if (k == "yozume_nodes") ok = number(v, 1, MaxNodes, yNodes);
        else if (k == "yozume_max") ok = number(v, 1, 1000000, yMost);
        else if (a == "version") { printf("toki-gpu %s\n", COMMIT); return 0; }
        else if (k == "in" && !v.empty()) in = v;
        else if (k == "out" && !v.empty()) out = v;
        else if (k == "ufz" || k == "rulef" || k == "post" || k == "hasYozume" || k == "inert" || k == "screen" || k == "firstFlaw" || k == "asked") { const std::string e = option(k, v, common, extra, false); if (!e.empty()) { fprintf(stderr, "%s\n", e.c_str()); return 2; } }
        else ok = false;
        if (!ok) { fprintf(stderr, "bad argument %s\n", argv[i]); return 2; }
    }
    { const std::string e = together(common, extra, false); if (!e.empty()) { fprintf(stderr, "%s\n", e.c_str()); return 2; } }
    if (quick) nodes = mn(nodes, QuickProof);
    yNodes = mn(yNodes, nodes);
    while (!rounds.empty() && rounds.back() >= nodes) rounds.pop_back();
    rounds.push_back(nodes);
    if (rounds.size() > 8 || Replies::ladder().size() > 8) { fprintf(stderr, "too many rounds\n"); return 2; }
    FILE* fi = in.empty() ? stdin : fopen(in.c_str(), "r");
    if (!fi) { fprintf(stderr, "cannot open %s\n", in.c_str()); return 2; }
    if (!out.empty() && in == out) { fprintf(stderr, "in and out are the same file\n"); return 2; }
    initTables(T);
    CK(cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync));  // do not spin a CPU core
    CK(cudaGetDeviceProperties(&pr, 0));
    const int kind = quick ? First : nodes <= QuickProof ? Light : Full;
    const int blocks = pr.multiProcessorCount * wps / WPB, slots = blocks * WPB;
    #ifndef RINGQ
#define RINGQ (1 << 19)
#endif
    const u32 ringG = 1 << 17, ringQ = RINGQ;  // groups and questions on the card at a time
    const u32 Load = 1 << 16;  // questions taken to the card before a launch
    size_t fr, tot; CK(cudaMemGetInfo(&fr, &tot));
    const size_t need = (size_t)slots * (sizeof(Slow) + sizeof(Hot) + (size_t)buckets * 64 + buckets / 8) + (size_t)ringQ * (sizeof(Fig) + sizeof(Res)) + ringG * (sizeof(Group) + 5) + (size_t)Load * (sizeof(Fig) + 4) + ringG * (sizeof(Group) + 4);
    fprintf(stderr, "toki-gpu %s, %s: %d searches, %.0f MB of %.0f MB free\n", COMMIT, pr.name, slots, need / 1e6, fr / 1e6);
    if (need + 200000000 > fr) { fprintf(stderr, "not enough memory: lower wps or buckets\n"); return 4; }
    FILE* fo = out.empty() ? stdout : fopen(out.c_str(), "w");
    if (!fo) { fprintf(stderr, "cannot open %s\n", out.c_str()); return 2; }
    Work w; memset(&w, 0, sizeof w);
    Tables* dT; Fig* dF; Group* dG; unsigned long long* dC;
    CK(cudaMalloc(&dT, sizeof T)); CK(cudaMemcpy(dT, &T, sizeof T, cudaMemcpyHostToDevice));
    CK(cudaMalloc(&dF, (size_t)ringQ * sizeof(Fig))); CK(cudaMalloc(&w.res, (size_t)ringQ * sizeof(Res)));
    CK(cudaMalloc(&dG, ringG * sizeof(Group))); CK(cudaMalloc(&w.over, ringG)); CK(cudaMemset(w.over, 0, ringG)); CK(cudaMalloc(&w.order, ringG * 4));
    Fig* sF; u32* sFa; Group* sG; u32* sGa;   // on their way
    CK(cudaMalloc(&sF, Load * sizeof(Fig))); CK(cudaMalloc(&sFa, Load * 4)); CK(cudaMalloc(&sG, ringG * sizeof(Group))); CK(cudaMalloc(&sGa, ringG * 4));
    CK(cudaMalloc(&dC, 16)); CK(cudaMemset(dC, 0, 16));
    CK(cudaMalloc(&w.hot, slots * sizeof(Hot))); CK(cudaMalloc(&w.slow, slots * sizeof(Slow)));
    CK(cudaMalloc(&w.tt, (size_t)slots * buckets * 64)); CK(cudaMalloc(&w.live, (size_t)slots * buckets / 8));
    {
        std::vector<Hot> idle(slots); memset(idle.data(), 0, slots * sizeof(Hot));
        for (auto& h : idle) { h.query = -1; h.group = -1; h.mode = MDone; }
        CK(cudaMemcpy(w.hot, idle.data(), slots * sizeof(Hot), cudaMemcpyHostToDevice));
    }
    w.T = dT; w.figs = dF; w.groups = dG; w.next = dC; w.done = dC + 1; w.ring = ringG; w.buckets = buckets; w.limit = limit; w.quick = quick; w.own = nullptr; w.ownLive = nullptr;
    w.cycles = (long long)ms * pr.clockRate;
    w.rounds = (int)rounds.size(); for (int i = 0; i < w.rounds; ++i) w.budget[i] = rounds[i];

    Reader rd; rd.quick = quick; rd.pawnMate = common.pawnMate; rd.extra = extra; rd.nodes = nodes; Yozume::Moves rdMoves(T); rd.moves = &rdMoves; std::thread th([&] { rd.run(fi); });
    struct Live { std::vector<Item> items; u32 first; Job* job; };
    std::deque<Batch> own;             // questions about other solutions, before anything new
    struct Told { Job* job; int ask, result, len; u32 nodes; };
    std::vector<Told> told;            // answers to them not looked at yet
    size_t jobs = 0, seeking = 0;                   // figures with hasYozume or a length under way
    Yozume::Moves moves(T);
    std::vector<int> tables;           // free ones
    size_t room = 1;                   // figures with a table at a time
    std::vector<Live> group(ringG); std::vector<u32> live, freeG;   // places in use, free ones
    for (u32 i = ringG; i-- > 0;) freeG.push_back(i);
    Pieces pieces(ringQ);
    u64 came = 0, finished = 0; u32 seen = 0;
    bool flushing = false, end = false, lengths = false;
    unsigned long long answered = 0;
    auto flush = [&] { if (fflush(fo) || ferror(fo)) { fprintf(stderr, "cannot write the answers\n"); _Exit(6); } };
    static const char* reason[] = {"skipped", "", "", "nodes", "depth", "moves", "inconsistent proof", "open", "nodes"};
    // The answer to one figure. other: -1 if not asked for other solutions.
    auto tell = [&](const Item& it, const Res& x, int other, const Job* job) {
        const int r = x.result; ++answered;
        static const char* word[] = {"no", "yes", "open"};
        if (!it.json) { fprintf(fo, "%s\t%d\t%u\t%d", it.id.c_str(), r, x.nodes, x.depth); if (it.yozume) fprintf(fo, "\t%d\t%s", other < 0 ? -1 : job->y->length, other < 0 || !it.e.yozume ? "-" : word[other]); fprintf(fo, "\n"); return; }
        fprintf(fo, "{\"id\":%s", it.id.empty() ? "null" : it.id.c_str());
        if (r == 9) fprintf(fo, ",\"verdict\":\"error\",\"error\":\"%s\"", quoted(it.bad).c_str());
        else if (r == RMate || r == RNoMate) fprintf(fo, ",\"verdict\":\"%s\",\"state\":\"proven\",\"nodes\":%u", r == RMate ? "mate" : "nomate", x.nodes);
        else if (r == RContra) fprintf(fo, ",\"verdict\":\"error\",\"error\":\"inconsistent proof\"");
        else fprintf(fo, ",\"verdict\":\"unknown\",\"reason\":\"%s\",\"nodes\":%u", reason[r], x.nodes);
        if (other >= 0 && job->y->length > 0) fprintf(fo, ",\"mateLen\":%d,\"mateLenMinimal\":true", job->y->length);
        if (other >= 0 && (it.e.yozume || it.e.inert)) {
            const Yozume& y = *job->y; const Bd& b = it.fig.b;
            static const char* left[] = {"no", "main", "final"};
            if (it.e.screen) { const char* f = flaw(y); fprintf(fo, f ? ",\"flaw\":\"%s\"" : ",\"flaw\":null", f); }
            if (y.amari >= 0) fprintf(fo, ",\"amari\":\"%s\"", left[y.amari]);
            if (it.e.yozume && (y.asked || !y.known)) fprintf(fo, ",\"hasYozume\":\"%s\"", word[other]);
            else if (it.e.yozume) fprintf(fo, ",\"hasYozumeReason\":\"flawed\"");
            if (it.e.inert && y.idleAsked) fprintf(fo, ",\"inert\":%s,\"inertUndecided\":%s,\"inertComplete\":%s", men(b, y.idle).c_str(), men(b, y.idleOpen).c_str(), any(y.idleOpen) ? "false" : "true");
            else if (it.e.inert) fprintf(fo, ",\"inertReason\":\"%s\"", y.known ? "flawed" : "no region");
            fprintf(fo, ",\"%s\":%llu,\"%s\":%d", it.e.yozume ? "hasYozumeNodes" : "inertNodes", job->nodes, it.e.yozume ? "hasYozumeQuestions" : "inertQuestions", y.questions);
        }
        fprintf(fo, ",\"engine\":\"toki-gpu\"}\n");
    };
    bool spare = false;   // nothing more to come before these are answered, and searches without work
    auto tellReply = [&](const Item& it, char state, const char* next, u32 limit, unsigned long long spent, const Replies* r, int root) {
        ++answered; const bool redo = r && r->redo;
        if (!it.json) { fprintf(fo, "%s\t%c\t%s\t%u\t%llu\t%d\n", it.id.c_str(), state, next, limit, spent, redo); return; }
        fprintf(fo, "{\"id\":%s,\"answer\":\"%c\"", it.id.empty() ? "null" : it.id.c_str(), state);
        if (*next) fprintf(fo, ",\"next\":\"%s\"", next);
        fprintf(fo, ",\"limit\":%u,\"nodes\":%llu", limit, spent);
        if (state == 'o') {
            int why = RNodes;
            for (const auto& x : r->seen) if (x.result == RDepth || x.result == RArena || (x.result == ROpen && why == RNodes)) why = x.result;
            fprintf(fo, ",\"reason\":\"%s\"", reason[why]);
        }
        if (redo) fprintf(fo, ",\"redo\":true");
        if (it.e.asked) {   // [reply, nodes allowed, outcome], "" for the position before any reply
            auto one = [&](const char* m, u32 n, int k) { fprintf(fo, "[\"%s\",%u,\"%s\"]", m, n, k == RMate ? "mate" : k == RNoMate ? "nomate" : k == RDepth || k == RArena ? reason[k] : "open"); };
            char old[6]; Replies::usi(it.reply, old);
            fprintf(fo, ",\"asked\":[");
            if (!r) one(old, limit, root);
            else for (size_t i = 0; i < r->seen.size(); ++i) { const auto& s = r->seen[i]; if (i) fprintf(fo, ","); one(s.move == -2 ? old : s.move == -1 ? "" : r->list[s.move].usi, s.nodes, s.result); }
            fprintf(fo, "]");
        }
        fprintf(fo, "}\n");
    };
    // Goes on with the figures whose questions were answered. Runs while the card is busy.
    auto follow = [&] {
        std::vector<Told> now; now.swap(told);
        for (const Told& t : now) {
            Job& j = *t.job;
            if (j.item.reply) {
                if (t.ask < 0) j.r.reset(new Replies(moves, *j.item.before, j.item.reply, j.item.limit, j.root.result, j.root.nodes));
                else { --j.out; j.r->more = spare ? 16 : 1; j.r->answer(t.ask, t.result, t.nodes); }
                for (auto& a : j.r->asks) {
                    Batch b; b.grouped = b.flush = false; b.job = &j;
                    Item x; x.ask = a.id; x.json = x.yozume = false; memset(&x.fig, 0, sizeof x.fig); x.fig.b = a.b; x.fig.turn = a.turn; x.fig.nodes = a.nodes;
                    b.items.push_back(std::move(x)); own.push_back(std::move(b)); ++j.out;
                }
                j.r->asks.clear();
                if (j.r->state && !j.told) {
                    j.told = true; ++seen;
                    if (j.r->contradiction) { j.root.result = RContra; tell(j.item, j.root, -1, nullptr); }
                    else tellReply(j.item, j.r->state, j.r->next(), j.r->limit, j.r->used, j.r.get(), 0);
                }
                if (j.told && !j.out) { delete &j; --seeking; }
                continue;
            }
            if (t.ask < 0) { const Extra& e = j.item.e; Yozume::Want want; want.yozume = e.yozume; want.inert = e.inert; want.first = e.first; want.region = e.yozume || e.inert; j.y.reset(new Yozume(moves, j.item.fig.b, yNodes, (int)yMost, want)); j.table = tables.back(); tables.pop_back(); }
            else { --j.out; if (!j.told) j.y->answer(t.ask, t.result, t.len); }
            if (!j.told) {
                // One group for the lengths, in their order, since they share the table. The others in small groups.
                Batch sets[2];
                auto send = [&](Batch& b) { if (!b.items.empty()) { j.out += (int)b.items.size(); own.push_back(std::move(b)); b = Batch(); } };
                if (!j.y->done()) for (auto& a : j.y->asks) {
                    Batch& b = sets[a.kind == KProve];
                    b.grouped = b.flush = false; b.job = &j; b.policy = a.policy;
                    Item x; x.ask = a.id; x.json = x.yozume = false; memset(&x.fig, 0, sizeof x.fig); x.fig.b = a.b; x.fig.turn = a.turn; x.fig.nodes = a.nodes; x.fig.kind = a.kind; x.fig.lo = a.lo; x.fig.hi = a.hi;
                    b.items.push_back(std::move(x));
                    if (a.kind == KProve && b.items.size() == Together) send(b);
                }
                send(sets[0]); send(sets[1]);
                j.y->asks.clear();
                if (j.y->done()) { j.told = true; if (j.y->contradiction) j.root.result = RContra; tell(j.item, j.root, j.y->contradiction ? -1 : j.y->state(), &j); ++seen; --jobs; tables.push_back(j.table); }
            }
            if (j.told && !j.out) delete &j;
        }
    };
    unsigned long long total = 0, questions = 0, launches = 0, starved = 0;
    std::vector<Res> res(ringQ); std::vector<u8> over(ringG);
    const auto t0 = std::chrono::steady_clock::now();
    auto since = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    double busyEnd = 0; unsigned long long busyNodes = 0; bool dry = false;
    for (;;) {
        // Take up new groups while there is room.
        std::vector<Fig> nf; std::vector<u32> fa, ga; std::vector<Group> ng;
        {
            std::unique_lock<std::mutex> l(rd.m);
            if (live.empty() && !flushing && own.empty() && told.empty()) { l.unlock(); flush(); l.lock(); rd.cv.wait(l, [&] { return !rd.q.empty() || rd.end; }); }
            auto open = [&]() -> std::deque<Batch>* {   // where the next group comes from
                if (!own.empty()) return &own;
                if (flushing || rd.q.empty() || (rd.q.front().items.size() == 1 && rd.q.front().items[0].yozume && jobs >= room)) return nullptr;
                return &rd.q;
            };
            std::deque<Batch>* from;
            while (!freeG.empty() && (from = open())) {
                Batch& b = from->front();
                if (b.flush) { flushing = true; from->pop_front(); break; }
                const u32 n = (u32)b.items.size();
                if (n > Load) { fprintf(stderr, "too many questions in one group\n"); _Exit(5); }
                Group g;
                if ((!nf.empty() && nf.size() + n > Load) || !pieces.take(n, g.first)) break; 
                g.count = n; g.round = b.grouped || b.policy ? 0 : (u32)w.rounds - 1; g.policy = b.policy; g.table = -1; g.fresh = 0;
                if (b.job && b.items[0].fig.kind != KProve) { g.table = b.job->table; g.fresh = !b.job->begun; b.job->begun = true; }
                for (u32 i = 0; i < n; ++i) { nf.push_back(b.items[i].fig); fa.push_back(g.first + i + (b.items[i].bad.empty() ? 0 : 1u << 31)); }
                ng.push_back(g); ga.push_back(freeG.back()); freeG.pop_back();
                Live v; v.items = std::move(b.items); v.first = g.first; v.job = b.job;
                if (v.items[0].yozume && v.items[0].bad.empty() && !jobs++ && !w.own) {   // the first one: tables for as many figures as there is memory
                    size_t free, all; CK(cudaMemGetInfo(&free, &all));
                    const size_t one = OwnBuckets * 64 + OwnBuckets / 8, spare = (size_t)300 << 20;
                    room = std::min((size_t)slots * 16, free > spare ? (free - spare) / one : 0);
                    if (room < 64) { fprintf(stderr, "not enough GPU memory for lengths: use a smaller hash or wps\n"); exit(2); }
                    CK(cudaMalloc(&w.own, room * OwnBuckets * 64)); CK(cudaMalloc(&w.ownLive, room * OwnBuckets / 8));
                    for (size_t i = room; i-- > 0;) tables.push_back((int)i);
                    fprintf(stderr, "lengths of %zu figures at a time, %.0f MB\n", room, room * one / 1e6);
                }
                group[ga.back()] = std::move(v); live.push_back(ga.back());
                if (from == &rd.q) rd.lines -= n;
                from->pop_front();
            }
            spare = (flushing || (rd.end && rd.q.empty())) && own.size() + live.size() < (size_t)slots;
            end = rd.end && rd.q.empty() && !jobs && !seeking;
            rd.cv.notify_all();
        }
        if (!ng.empty()) {
            CK(cudaMemcpy(sF, nf.data(), nf.size() * sizeof(Fig), cudaMemcpyHostToDevice)); CK(cudaMemcpy(sFa, fa.data(), fa.size() * 4, cudaMemcpyHostToDevice));
            CK(cudaMemcpy(sG, ng.data(), ng.size() * sizeof(Group), cudaMemcpyHostToDevice)); CK(cudaMemcpy(sGa, ga.data(), ga.size() * 4, cudaMemcpyHostToDevice));
            Fresh f; f.figs = sF; f.figAt = sFa; f.figs_ = (u32)nf.size(); f.groups = sG; f.groupAt = sGa; f.groups_ = (u32)ng.size(); f.start = came;
            place<<<(f.figs_ + 255) / 256, 256>>>(w, f);   // no group is empty
            CK(cudaGetLastError());
            came += ng.size();
        }
        if (live.empty()) {
            if (!told.empty()) { follow(); continue; }
            if (!own.empty()) continue;
            if (flushing) { fprintf(fo, "\n"); flush(); flushing = false; continue; }
            if (end) break;
            continue;
        }
        w.count = came;
        if (jobs) lengths = true;
        if (lengths) kernel<WPB, Every><<<blocks, WPB * 32>>>(w);
        else if (kind == First) kernel<WPB, First><<<blocks, WPB * 32>>>(w);
        else if (kind == Light) kernel<WPB, Light><<<blocks, WPB * 32>>>(w);
        else kernel<WPB, Full><<<blocks, WPB * 32>>>(w);
        CK(cudaGetLastError());
        follow();
        unsigned long long c[2]; CK(cudaMemcpy(c, dC, 16, cudaMemcpyDeviceToHost));
        ++launches;
        if (end && !dry && c[0] >= w.count) {  // from here on searches run idle
            dry = true; busyEnd = since(); busyNodes = total;
            CK(cudaMemcpy(res.data(), w.res, (size_t)ringQ * sizeof(Res), cudaMemcpyDeviceToHost));
            for (u32 g : live) for (size_t i = 0; i < group[g].items.size(); ++i) busyNodes += res[group[g].first + i].nodes;
        }
        if (c[0] > w.count) { c[0] = w.count; CK(cudaMemcpy(dC, c, 8, cudaMemcpyHostToDevice)); ++starved; }
        if (c[1] == finished) continue;
        finished = c[1];
        CK(cudaMemcpy(over.data(), w.over, ringG, cudaMemcpyDeviceToHost));
        CK(cudaMemcpy(res.data(), w.res, (size_t)ringQ * sizeof(Res), cudaMemcpyDeviceToHost));
        size_t kept = 0;
        for (size_t k = 0; k < live.size(); ++k) {
            Live& v = group[live[k]];
            if (!over[live[k]]) { live[kept++] = live[k]; continue; }
            for (size_t i = 0; i < v.items.size(); ++i) {
                const Res& x = res[v.first + i]; Item& it = v.items[i];
                total += x.nodes; ++questions;
                if (v.job) { v.job->nodes += x.nodes; told.push_back({v.job, it.ask, x.result, x.depth, x.nodes}); continue; }
                if (it.reply && it.bad.empty() && x.result != RContra) {
                    if (x.result == RNoMate) { tellReply(it, 'k', "", Replies::enough(it.limit, x.nodes), x.nodes, nullptr, RNoMate); ++seen; continue; }
                    Job* job = new Job; job->item = std::move(it); job->root = x; ++seeking; told.push_back({job, -1, 0, 0, 0}); continue;
                }
                if (it.yozume && it.bad.empty()) {
                    if (x.result == RMate) { Job* job = new Job; job->item = std::move(it); job->root = x; told.push_back({job, -1, 0, 0, 0}); continue; }
                    --jobs;
                }
                tell(it, x, -1, nullptr);
            }
            if (!v.job && !v.items[0].reply && !(v.items[0].yozume && res[v.first].result == RMate)) ++seen;
            pieces.give(v.first, (u32)v.items.size()); freeG.push_back(live[k]);
            v.items.clear();
        }
        live.resize(kept);
        flush();
    }
    th.join();
    const double s = since();
    fprintf(stderr, "%u figures, %llu questions, %llu nodes, %.2f s (all taken up after %.2f s, until then %.2f Mnodes/s), %llu launches, %.0f figures/s, %.2f Mnodes/s\n",
            seen, questions, total, s, busyEnd, busyEnd > 0 ? busyNodes / busyEnd / 1e6 : 0, launches, seen / s, total / s / 1e6);
#ifdef PROF
    unsigned long long pt[8]; CK(cudaMemcpyFromSymbol(pt, profT, sizeof pt)); double sum = 0; for (int i = 0; i < 7; ++i) sum += pt[i];
    const char* nm[] = {"checks", "evasions", "flights", "mate1", "children", "select", "back"};
    for (int i = 0; i < 7; ++i) fprintf(stderr, "  %-9s %5.1f %%  %6.0f clocks a node\n", nm[i], 100 * pt[i] / sum, (double)pt[i] / total);
#endif
    if (fo != stdout ? fclose(fo) != 0 : fflush(fo) != 0) { fprintf(stderr, "cannot write the answers\n"); return 6; }
    if (rd.failed) { fprintf(stderr, "cannot read all questions\n"); return 6; }
    if (answered != rd.taken) { fprintf(stderr, "%llu lines but %llu answers\n", rd.taken, answered); return 5; }
    return 0;
}
