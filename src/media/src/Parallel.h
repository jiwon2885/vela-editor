// Internal (vela_media only): data-parallel loops on one bounded worker pool.
//
// Used for per-row (or per-column) image work: every index is processed by exactly one
// call with the same arithmetic as a serial loop, so results never depend on the thread
// count. The pool has min(hardware threads, 8) - 1 workers (VELA_THREADS overrides the
// total; 1 = serial) shared by all renderers; the calling thread always takes part, so
// nested or concurrent calls cannot deadlock.
#pragma once

#include <functional>

namespace vela::detail {

// Calls fn(begin, end) for consecutive ranges covering [0, n); ranges have at least
// `grain` indices (except the last). Returns when all ranges are done. Exceptions thrown
// by fn are rethrown in the caller (the first one).
void parallelFor(int n, int grain, const std::function<void(int, int)>& fn);

// Total threads a parallelFor may use (workers + caller).
int parallelThreads();

}  // namespace vela::detail
