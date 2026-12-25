#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <system_error>
#include <thread>
#include <vector>

namespace aa {

// Calls fn(0) to fn(count - 1), on several threads (this one included, `max_threads` at most), in
// no particular order, and returns once all are done. Every call is made even if one throws; the
// exception of the lowest index is then thrown again, so that an error does not depend on timing.
template <typename Fn>
void parallel_for(size_t count, size_t max_threads, const Fn& fn) {
  std::vector<std::exception_ptr> errors(count);
  std::atomic<size_t> next{0};
  auto work = [&] {
    for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;) {
      try {
        fn(i);
      } catch (...) {
        errors[i] = std::current_exception();
      }
    }
  };
  const size_t threads = std::min({count, max_threads, size_t(std::max(1u, std::thread::hardware_concurrency()))});
  std::vector<std::jthread> others;
  others.reserve(threads);
  for (size_t t = 1; t < threads; ++t) {
    try {
      others.emplace_back(work);
    } catch (const std::system_error&) {  // no more threads to be had: those there do the work
      break;
    }
  }
  work();
  others.clear();  // joined
  for (const auto& e : errors) {
    if (e) std::rethrow_exception(e);
  }
}

}  // namespace aa
