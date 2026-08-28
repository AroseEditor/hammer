#include "signals.h"

#include <atomic>
#include <csignal>

namespace hammer {
namespace {

// lock-free so the handler stays async-signal-safe, atomic so the worker threads racing
// against it are not undefined behaviour
std::atomic<int> g_stop{0};
static_assert(std::atomic<int>::is_always_lock_free);

extern "C" void on_interrupt(int) { g_stop.store(1, std::memory_order_relaxed); }

}

void install_signal_handlers() {
  std::signal(SIGINT, on_interrupt);
  std::signal(SIGTERM, on_interrupt);
}

bool stop_requested() { return g_stop.load(std::memory_order_relaxed) != 0; }

void request_stop() { g_stop.store(1, std::memory_order_relaxed); }

void clear_stop() { g_stop.store(0, std::memory_order_relaxed); }

}
