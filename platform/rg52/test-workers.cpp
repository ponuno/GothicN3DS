// c++ -std=c++20 -pthread test-workers.cpp -o test-workers
#include "workers.h"
#include <cassert>

int main() {
    std::vector<std::atomic<int>> counts(2275);
    try {
        Workers::parallelTasks(100,[](size_t i){ if(i==17) throw 17; });
        assert(false);
    } catch(int i) { assert(i==17); }
    auto run=[&] {
        for(int batch=0;batch<100;++batch) {
            Workers::parallelTasks(counts,[](auto& n){++n;});
            for(size_t n:{0,1,2,3,4,32,33,129}) {
                std::atomic<int> total=0;
                Workers::parallelTasks(n,[&](size_t i){
                    assert(i<n);
                    Workers::parallelTasks(5,[&](size_t j){assert(j<5);++total;});
                });
                assert(total==int(n*5));
            }
        }
    };
    std::thread second(run);
    run();
    second.join();
    for(auto& n:counts) assert(n==200);
}
