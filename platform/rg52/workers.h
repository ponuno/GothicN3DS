#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>
#include <pthread.h>

class Workers final {
public:
    static void setThreadName(const char* name) { pthread_setname_np(pthread_self(),name); }
    static uint8_t maxThreads() {
        static const auto n=std::clamp(std::thread::hardware_concurrency(),1u,4u);
        return uint8_t(n);
    }
    template<class T,class F>
    static void parallelTasks(std::vector<T>& data,const F& fn) {
        dispatch(data.size(),32,[&](size_t i){ fn(data[i]); });
    }
    template<class F>
    static void parallelTasks(size_t count,const F& fn) { dispatch(count,1,fn); }

    Workers() {
        for(unsigned i=1;i<maxThreads();++i)
            threads.emplace_back([this,i]{ worker(i); });
    }
    ~Workers() {
        {
            std::lock_guard lock(sync);
            quit=true;
        }
        wake.notify_all();
        for(auto& t:threads) t.join();
    }
private:
    std::vector<std::thread> threads;
    std::mutex sync;
    std::atomic_flag busy=ATOMIC_FLAG_INIT;
    std::condition_variable wake,done;
    std::function<void(size_t)> job;
    std::atomic<size_t> next{0};
    size_t count=0,generation=0,helpers=0,pending=0,chunk=1;
    std::exception_ptr failure;
    bool quit=false;

    static Workers& instance() { static Workers pool; return pool; }
    template<class F>
    static void dispatch(size_t n,size_t grain,const F& fn) {
        auto& p=instance();
        // Nested calls must never wait for their own parent batch.
        if(n<=grain || p.threads.empty() || p.busy.test_and_set()) {
            for(size_t i=0;i<n;++i) fn(i);
            return;
        }
        struct Release { Workers& pool; ~Release(){pool.busy.clear();} } guard{p};
        std::unique_lock lock(p.sync);
        p.job=[&](size_t i){ fn(i); };
        p.count=n;
        // Most entries in mainland arrays are culled; amortize atomic traffic.
        p.chunk=(grain>1 && n>=512) ? 8 : 1;
        p.failure=nullptr;
        p.next=0;
        p.pending=p.helpers=std::min(p.threads.size(),(n-1)/grain);
        ++p.generation;
        lock.unlock();
        p.wake.notify_all();
        p.consume();
        lock.lock();
        p.done.wait(lock,[&]{return p.pending==0;});
        p.job={};
        if(p.failure) std::rethrow_exception(p.failure);
    }
    void consume() {
        try {
            for(;;) {
                auto i=next.fetch_add(chunk,std::memory_order_relaxed);
                if(i>=count) return;
                const auto end=std::min(count,i+chunk);
                for(;i<end;++i) job(i);
            }
        } catch(...) {
            next.store(count);
            std::lock_guard lock(sync);
            if(!failure) failure=std::current_exception();
        }
    }
    void worker(size_t id) {
        setThreadName("Workers");
        size_t seen=0;
        std::unique_lock lock(sync);
        for(;;) {
            wake.wait(lock,[&]{return quit || generation!=seen;});
            if(quit) return;
            seen=generation;
            if(id>helpers) continue;
            lock.unlock();
            consume();
            lock.lock();
            if(--pending==0) done.notify_one();
        }
    }
};
