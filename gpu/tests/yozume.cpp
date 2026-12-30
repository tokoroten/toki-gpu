// yozume.h with the search of one lane on the CPU. host-yozume NODES MOST THREADS < figures (number TAB sfen)
#include "../yozume.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <iostream>
#include <string>
#include <thread>
static std::string men(B3 m) { std::string r; while (any(m)) { const int s = pop(m); r += (char)('1' + s % 9); r += (char)('a' + s / 9); } return r.empty() ? "-" : r; }
int main(int argc, char** argv) {
    const u32 nodes = atoi(argv[1]), buckets = 16384; const int most = atoi(argv[2]), jobs = atoi(argv[3]);
    static Tables T; initTables(T);
    struct Item { std::string id; Bd b; int turn, bad, root, state, asked, len, amari = -1; bool known = false, asked2 = false, idleAsked = false; B3 idle = zero3(), open = zero3(); u64 n, part[3]; };
    std::vector<Item> in;
    for (std::string l; std::getline(std::cin, l);) { const auto t = l.find('\t'); Item x; x.id = l.substr(0, t); x.bad = parseSfen(T, l.c_str() + t + 1, x.b, x.turn) != 0; x.root = x.asked = 0; x.state = 2; x.n = 0; x.len = -1; x.part[0] = x.part[1] = x.part[2] = 0; in.push_back(x); }
    Yozume::Want want; want.region = want.yozume = want.inert = true; if (argc > 4) want.first = true;   // as screen
    std::atomic<size_t> next{0};
    auto work = [&] {
        auto h = std::make_unique<Hot>(); auto g = std::make_unique<Slow>();
        std::vector<Bucket> tt(buckets); std::vector<u32> live(buckets / 32);
        Search<One> s(T, *h, *g, tt.data(), live.data(), buckets - 1, One());
        Yozume::Moves moves(T);
        Search<One, true> first(T, *h, *g, tt.data(), live.data(), buckets - 1, One());
        Length<One> l(first);
        auto solve = [&](const Yozume::Ask& a, u64& n) {
            s.fresh(); h->pawnMate = 0; h->b = a.b; h->turn = a.turn; h->budget = a.nodes; h->kind = a.kind; h->qlo = a.lo; h->qhi = a.hi;
            if (a.kind != KProve) { l.begin(); while (h->mode != MDone) l.stepOnce(); }
            else { s.begin(); for (;;) { while (h->mode != MDone) s.stepOnce(); const int p = s.nextPass(); if (p < 0) break; h->b = a.b; s.startPass(p); } }
            n += h->nodes; return h->result;
        };
        for (size_t i; (i = next++) < in.size();) {
            Item& x = in[i];
            if (x.bad || x.turn != Atk) continue;
            x.root = solve({0, KProve, Atk, 0, 0, x.b, nodes}, x.n);
            if (x.root != RMate) continue;
            std::vector<u32> budgets; for (u32 n : {300u, 3000u}) if (n < nodes) budgets.push_back(n);
            budgets.push_back(nodes);
            Yozume y(moves, x.b, nodes, budgets, most, want);
            std::deque<Yozume::Ask> q;
            for (;;) {
                q.insert(q.end(), y.asks.begin(), y.asks.end()); y.asks.clear();
                if (y.done() || q.empty()) break;
                const auto a = q.front(); q.pop_front();
                u64 k = 0; const int r = solve(a, k); x.part[a.kind] += k; x.n += k; y.answer(a.id, r, h->maxPly);
            }
            x.state = y.done() ? y.state() : 9; x.len = y.length; x.known = y.known; x.amari = y.amari; x.asked2 = y.asked; x.idleAsked = y.idleAsked; x.idle = y.idle; x.open = y.idleOpen; x.asked = y.questions;
        }
    };
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> t; for (int i = 0; i < jobs; ++i) t.emplace_back(work); for (auto& x : t) x.join();
    u64 sum = 0, part[3] = {0, 0, 0};
    for (auto& x : in) { sum += x.n; for (int i = 0; i < 3; ++i) part[i] += x.part[i]; printf("%s\t%d\t%d\t%d\t%llu\t%d\t%d\t%d\t%d\t%s\t%s\n", x.id.c_str(), x.root, x.state, x.asked, (unsigned long long)x.n, x.len, x.amari, x.asked2, x.idleAsked, men(x.idle).c_str(), men(x.open).c_str()); }
    fprintf(stderr, "%zu figures, wrong checks %llu, lengths %llu, interpositions %llu, all %llu nodes, %.2f s\n", in.size(), (unsigned long long)part[0], (unsigned long long)part[1], (unsigned long long)part[2], (unsigned long long)sum, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}
