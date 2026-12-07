#include "Parallel.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace vela::detail {

namespace {

struct Job {
    const std::function<void(int, int)>* fn = nullptr;
    int n = 0, chunk = 1, chunks = 0;
    std::atomic<int> next{0};  // next chunk to claim
    std::atomic<int> done{0};  // chunks finished
    std::mutex m;
    std::condition_variable finished;
    std::exception_ptr error;  // first exception (guarded by m)

    // Claims and runs chunks until none are left. Returns true if it finished the last one.
    void work() {
        for (int c; (c = next.fetch_add(1)) < chunks;) {
            const int b = c * chunk, e = std::min(n, b + chunk);
            try {
                (*fn)(b, e);
            } catch (...) {
                std::lock_guard l(m);
                if (!error) error = std::current_exception();
            }
            if (done.fetch_add(1) + 1 == chunks) {
                std::lock_guard l(m);
                finished.notify_all();
            }
        }
    }
};

class Pool {
public:
    explicit Pool(int threads) : threads_(std::max(1, threads)) {
        for (int i = 1; i < threads_; ++i) workers_.emplace_back([this] { loop(); });
    }
    ~Pool() {  // static destruction at process exit: wake and join the workers
        {
            std::lock_guard l(m_);
            quit_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) t.join();
    }
    int threads() const { return threads_; }

    void run(const std::shared_ptr<Job>& job) {
        if (threads_ > 1 && job->chunks > 1) {
            {
                std::lock_guard l(m_);
                jobs_.push_back(job);
            }
            cv_.notify_all();
        }
        job->work();  // the caller works too
        {
            std::unique_lock l(job->m);
            job->finished.wait(l, [&] { return job->done.load() == job->chunks; });
        }
        if (threads_ > 1 && job->chunks > 1) {
            std::lock_guard l(m_);
            jobs_.erase(std::remove(jobs_.begin(), jobs_.end(), job), jobs_.end());
        }
        if (job->error) std::rethrow_exception(job->error);
    }

private:
    void loop() {
        while (true) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock l(m_);
                cv_.wait(l, [&] {
                    if (quit_) return true;
                    // Drop jobs whose chunks are all claimed; take the oldest open one.
                    while (!jobs_.empty() && jobs_.front()->next.load() >= jobs_.front()->chunks) jobs_.pop_front();
                    return !jobs_.empty();
                });
                if (quit_) return;
                job = jobs_.front();
            }
            job->work();
        }
    }

    const int threads_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<Job>> jobs_;
    std::vector<std::thread> workers_;
    bool quit_ = false;
};

int configuredThreads() {
    if (const char* env = std::getenv("VELA_THREADS")) {
        const int v = std::atoi(env);
        if (v >= 1) return std::min(v, 64);
    }
    return int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
}

// Deliberately leaked: idle workers blocked on a condition variable are harmless at exit,
// whereas destroying (joining) them during static destruction could race late callers or
// deadlock under the Windows loader lock if this code ever lives in a DLL.
Pool& pool() {
    static Pool* p = new Pool(configuredThreads());
    return *p;
}

}  // namespace

int parallelThreads() { return pool().threads(); }

void parallelFor(int n, int grain, const std::function<void(int, int)>& fn) {
    if (n <= 0) return;
    grain = std::max(1, grain);
    Pool& p = pool();
    // About four chunks per thread balances uneven rows without much overhead.
    const int target = std::max(1, std::min(n / grain, p.threads() * 4));
    if (target <= 1 || p.threads() <= 1) {
        fn(0, n);
        return;
    }
    auto job = std::make_shared<Job>();
    job->fn = &fn;
    job->n = n;
    job->chunk = (n + target - 1) / target;
    job->chunks = (n + job->chunk - 1) / job->chunk;
    p.run(job);
}

}  // namespace vela::detail
