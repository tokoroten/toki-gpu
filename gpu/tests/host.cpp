// The search of toki-gpu with one lane on the CPU, for tests and debugging.
#include "../search.h"
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <chrono>
#include <memory>
#include <cstdlib>
#include <cstring>
// host ROUNDS BUCKETS THREADS [allow] < questions, as reference.cpp.
int main(int argc, char** argv) {
    std::vector<u32> rounds;
    for (char* q = strtok(argv[1], ","); q; q = strtok(nullptr, ",")) rounds.push_back(atoi(q));
    const u32 buckets = atoi(argv[2]);
    const int jobs = atoi(argv[3]);
    const int pawnMate = argc > 4 && !strcmp(argv[4], "allow");
    static Tables T; initTables(T);
    struct Item { std::string id; Bd b; int turn, result; u64 nodes; int depth; };
    std::vector<Item> in; std::vector<size_t> start;
    for (std::string l; std::getline(std::cin, l);) {
        auto tab = l.find('\t');
        Item x; x.id = l.substr(0, tab); x.nodes = 0; x.depth = 0;
        x.result = parseSfen(T, l.c_str() + tab + 1, x.b, x.turn) ? 9 : 0;
        if (in.empty() || in.back().id != x.id) start.push_back(in.size());
        in.push_back(x);
    }
    start.push_back(in.size());
    std::atomic<size_t> next{0};
    auto t0 = std::chrono::steady_clock::now();
    auto work = [&] {
        auto h = std::make_unique<Hot>(); auto g = std::make_unique<Slow>();
        std::vector<Bucket> tt(buckets); std::vector<u32> live(buckets / 32);
        Search<One> s(T, *h, *g, tt.data(), live.data(), buckets - 1, One());
        for (size_t f; (f = next++) + 1 < start.size();) {
            s.fresh(); h->pawnMate = pawnMate;
            bool mate = false;
            for (u32 budget : rounds) for (size_t i = start[f]; i < start[f + 1] && !mate; ++i) {
                Item& x = in[i];
                if (x.result && x.result < 3) continue;
                if (x.result == 9) continue;
                h->b = x.b; h->turn = x.turn; h->budget = budget;
                s.begin();
                for (;;) {
                    while (h->mode != MDone) s.stepOnce();
                    const int p = s.nextPass();
                    if (p < 0) break;
                    h->b = x.b;
                    s.startPass(p);
                }
                x.result = h->result; x.nodes += h->nodes; if (h->maxPly > x.depth) x.depth = h->maxPly;
                mate = x.result == RMate;
            }
        }
    };
    std::vector<std::thread> t;
    for (int i = 0; i < jobs; ++i) t.emplace_back(work);
    for (auto& x : t) x.join();
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    u64 total = 0;
    for (auto& x : in) { total += x.nodes; printf("%s\t%d\t%llu\t%d\n", x.id.c_str(), x.result, (unsigned long long)x.nodes, x.depth); }
    fprintf(stderr, "host: %zu questions, %llu nodes, %.2f s, %.2f Mnodes/s, hot %zu slow %zu\n", in.size(), (unsigned long long)total, s, total / s / 1e6, sizeof(Hot), sizeof(Slow));
}
