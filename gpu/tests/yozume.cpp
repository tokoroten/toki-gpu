// yozume.h with the search of one lane on the CPU. host-yozume NODES MOST THREADS < figures (number TAB sfen)
#include "../yozume.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <iostream>
#include <string>
#include <thread>
int main(int argc, char** argv) {
    const u32 nodes = atoi(argv[1]), buckets = 16384; const int most = atoi(argv[2]), jobs = atoi(argv[3]);
    static Tables T; initTables(T);
    struct Item { std::string id; Bd b; int turn, bad, root, state, asked; u64 n; };
    std::vector<Item> in;
    for (std::string l; std::getline(std::cin, l);) { const auto t = l.find('\t'); Item x; x.id = l.substr(0, t); x.bad = parseSfen(T, l.c_str() + t + 1, x.b, x.turn) != 0; x.root = x.asked = 0; x.state = 2; x.n = 0; in.push_back(x); }
    std::atomic<size_t> next{0};
    auto work = [&] {
        auto h = std::make_unique<Hot>(); auto g = std::make_unique<Slow>();
        std::vector<Bucket> tt(buckets); std::vector<u32> live(buckets / 32);
        Search<One> s(T, *h, *g, tt.data(), live.data(), buckets - 1, One());
        Yozume::Moves moves(T);
        auto solve = [&](const Bd& b, int turn, u32 budget, u64& n) {
            s.fresh(); h->pawnMate = 0; h->b = b; h->turn = turn; h->budget = budget; s.begin();
            for (;;) { while (h->mode != MDone) s.stepOnce(); const int p = s.nextPass(); if (p < 0) break; h->b = b; s.startPass(p); }
            n += h->nodes; return h->result;
        };
        for (size_t i; (i = next++) < in.size();) {
            Item& x = in[i];
            if (x.bad || x.turn != Atk) continue;
            x.root = solve(x.b, Atk, nodes, x.n);
            if (x.root != RMate) continue;
            std::vector<u32> budgets; for (u32 n : {300u, 10000u}) if (n < nodes) budgets.push_back(n);
            budgets.push_back(nodes);
            Yozume y(moves, x.b, budgets, most);
            y.start();
            std::deque<Yozume::Ask> q;
            for (;;) {
                q.insert(q.end(), y.asks.begin(), y.asks.end()); y.asks.clear();
                if (y.done() || q.empty()) break;
                const auto a = q.front(); q.pop_front();
                y.answer(a.id, solve(a.b, Def, a.nodes, x.n));
            }
            x.state = y.done() ? y.state() : 9; x.asked = y.questions;
        }
    };
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> t; for (int i = 0; i < jobs; ++i) t.emplace_back(work); for (auto& x : t) x.join();
    u64 sum = 0;
    for (auto& x : in) { sum += x.n; printf("%s\t%d\t%d\t%d\t%llu\n", x.id.c_str(), x.root, x.state, x.asked, (unsigned long long)x.n); }
    fprintf(stderr, "%zu figures, %llu nodes, %.2f s\n", in.size(), (unsigned long long)sum, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}
