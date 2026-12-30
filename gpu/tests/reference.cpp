// Toki itself with the question toki-gpu answers, to compare verdicts and node counts.
// Input lines: number, tab, SFEN. Output: number, verdict (1 mate, 2 no mate, 3 open), nodes, depth.
#include "engine.hpp"
#include <cstdio>
#include <cstring>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
namespace tsume {
class Session {
public:
    using Impl = Solver::Impl;
    // Session::prepare and Session::prove for a question without a length limit.
    static int run(Impl& e, const Board& pos, Side turn, std::uint64_t allowance, bool keep, unsigned long long& n, int& depth) {
        Limits limits{allowance,0,nullptr};
        if (!keep) e.start(pos,limits,true,Rules::Legal);
        else {
            e.rules = Rules::Legal; e.joint = nullptr; e.frame_offset = 0; e.probe_nodes = 0;
            e.budget.init(limits);
            e.archive.reset();
            e.path.clear();
            e.history.prior.reset(); e.history.watch = nullptr; e.history.reset();
        }
        Board b = pos;
        e.archive.enabled = false;
        search::Value v = e.raw_value(b,turn);
        try {
            if (!v.solved()) {
                e.fold_checks = true;
                v = e.scout(b,turn,0,1<<14,search::Inf-1);
                if (!v.solved()) v = e.initial_proof(b,turn);
            }
        } catch (search::Stop&) { v = search::Value::estimate(1,1,0); }
        e.fold_checks = false;
        n = e.budget.stats.nodes;
        depth = e.budget.stats.depth;
        return v.mate() ? 1 : v.nomate() ? 2 : 3;
    }
};
}
// reference ROUNDS MB THREADS [allow] < questions (allow: mate by a pawn drop is legal). Lines with the same number are the questions about one
// figure: they share the table, and the first mate ends the figure (Session::find_yozume).
int main(int argc, char** argv) {
    using namespace tsume;
    std::vector<std::uint64_t> rounds;
    for (char* q=strtok(argv[1],","); q; q=strtok(nullptr,",")) rounds.push_back(strtoull(q,nullptr,10));
    const int hash = atoi(argv[2]), jobs = atoi(argv[3]);
    struct Item { std::string id, sfen; int result; unsigned long long nodes; int depth; };
    std::vector<Item> in;
    std::vector<size_t> start;
    for (std::string l; std::getline(std::cin,l);) {
        auto tab = l.find('\t');
        Item x{l.substr(0,tab),l.substr(tab+1),0,0,0};
        if (in.empty() || in.back().id!=x.id) start.push_back(in.size());
        in.push_back(x);
    }
    start.push_back(in.size());
    std::atomic<size_t> next{0};
    auto t0 = std::chrono::steady_clock::now();
    table::initialize();
    const bool allow = argc>4 && !strcmp(argv[4],"allow");
    auto work = [&] {
        switches.pawn_mate = allow;
        auto e = std::make_unique<Session::Impl>(hash);
        for (size_t g; (g = next++)+1 < start.size();) {
            bool keep = false, mate = false;
            for (auto allowance : rounds) for (size_t i=start[g]; i<start[g+1] && !mate; ++i) {
                auto& x = in[i];
                if (x.result && x.result!=3) continue;
                try {
                    Board b = Board::parse(x.sfen);
                    Side turn = x.sfen.find(" w ")!=std::string::npos ? Defend : Attack;
                    b.validate(turn);
                    if (b.king[Attack]!=None) throw std::invalid_argument("king");
                    unsigned long long n;
                    int d;
                    x.result = Session::run(*e,b,turn,allowance,keep,n,d);
                    x.nodes += n; x.depth = std::max(x.depth,d);
                    keep = true;
                    mate = x.result==1;
                } catch (const std::invalid_argument&) { x.result = 9; }
            }
        }
    };
    std::vector<std::thread> t;
    for (int i=0; i<jobs; ++i) t.emplace_back(work);
    for (auto& x : t) x.join();
    for (auto& x : in) if (!x.result) {  // skipped, but refused all the same
        try {
            Board b = Board::parse(x.sfen);
            b.validate(x.sfen.find(" w ")!=std::string::npos ? Defend : Attack);
            if (b.king[Attack]!=None) x.result = 9;
        } catch (const std::invalid_argument&) { x.result = 9; }
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count();
    unsigned long long total = 0;
    for (auto& x : in) { total += x.nodes; printf("%s\t%d\t%llu\t%d\n",x.id.c_str(),x.result,x.nodes,x.depth); }
    fprintf(stderr,"ref: %zu questions, %zu figures, %llu nodes, %.2f s, %.0f figures/s, %.2f Mnodes/s\n",in.size(),start.size()-1,total,s,(start.size()-1)/s,total/s/1e6);
}
