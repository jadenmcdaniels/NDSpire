/*
    Force-included (-include speed/nothreads.h) in the single-threaded
    builds: the Ndless toolchain's libstdc++ is built with the "single" thread
    model, which has no std::mutex or std::condition_variable. NooDS only
    uses them to hand frames and audio buffers between threads; with
    threaded2D/threaded3D off, the fps limiter off and no audio consumer,
    one thread does everything, so locks and waits can be no-ops.
    std::thread creation is compiled out with NO_THREADS (gpu.cpp,
    gpu_3d_renderer.cpp).
*/

#pragma once

#ifdef __cplusplus
#include <bits/c++config.h>
#ifndef _GLIBCXX_HAS_GTHREADS
#include <chrono>
#include <mutex> // std::lock_guard and std::unique_lock exist without gthreads

namespace std {
class mutex {
public:
    void lock() {}
    void unlock() {}
    bool try_lock() { return true; }
};

class condition_variable {
public:
    void notify_one() noexcept {}
    void notify_all() noexcept {}

    // Nothing else can change the predicate, so report it as it is now
    template <class Lock, class Rep, class Period, class Pred>
    bool wait_for(Lock &, const chrono::duration<Rep, Period> &, Pred pred) { return pred(); }
    template <class Lock, class Pred>
    void wait(Lock &, Pred) {}
};
}
#endif
#endif
