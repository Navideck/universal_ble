#include "unleased.h"

#include <stdexcept>

#include <chrono>
#include <iostream>

using universal_ble::AsyncOperationTracker;

namespace {
bool Check(bool condition, const char *expression, int line) {
  if (condition) {
    return true;
  }
  std::cerr << "CHECK failed at line " << line << ": " << expression
            << std::endl;
  return false;
}
}  // namespace

#define CHECK(expression)                              \
  do {                                                 \
    if (!Check((expression), #expression, __LINE__)) { \
      return 1;                                        \
    }                                                  \
  } while (false)

struct ThrowingAwaiter {
  AsyncOperationTracker *close_on_suspend = nullptr;

  bool await_ready() const { return false; }
  void await_suspend(int) const {
    if (close_on_suspend)
      close_on_suspend->Close();
    throw std::runtime_error("scheduling failed");
  }
  void await_resume() const {}
};

int main() {
  {
    AsyncOperationTracker tracker;
    auto first = tracker.TryAcquire();
    CHECK(first.has_value());
    auto retained_copy = first.value();
    first.reset();
    CHECK(!tracker.IsIdle());
    retained_copy.reset();
    CHECK(tracker.IsIdle());
  }

  {
    AsyncOperationTracker tracker;
    auto operation = tracker.TryAcquire();
    CHECK(operation.has_value());
    tracker.Close();
    CHECK(!tracker.TryAcquire().has_value());
    CHECK(!tracker.WaitUntilIdleFor(std::chrono::milliseconds(1)));

    operation.reset();
    CHECK(tracker.WaitUntilIdleFor(std::chrono::milliseconds(1)));
  }

  // ScopedLease keeps the owner busy only while held, and refuses to
  // re-acquire once the owner has closed the tracker, even after the owner
  // itself is gone.
  {
    std::optional<AsyncOperationTracker> owner(std::in_place);
    universal_ble::ScopedLease lease(*owner);
    CHECK(!lease.Held());
    CHECK(lease.Acquire());
    CHECK(lease.Held());
    CHECK(!owner->IsIdle());
    lease.Release();
    CHECK(!lease.Held());
    CHECK(owner->IsIdle());
    CHECK(lease.Acquire());
    owner->Close();
    lease.Release();
    CHECK(owner->WaitUntilIdleFor(std::chrono::milliseconds(1)));
    owner.reset();
    CHECK(!lease.Acquire());
    CHECK(!lease.Held());
  }

  for (const bool shutting_down : {false, true}) {
    AsyncOperationTracker tracker;
    universal_ble::ScopedLease lease(tracker);
    CHECK(lease.Acquire());
    ThrowingAwaiter inner{shutting_down ? &tracker : nullptr};
    universal_ble::Unleased awaiter(lease, std::move(inner));
    CHECK(!awaiter.await_ready());
    CHECK(tracker.IsIdle());
    try {
      awaiter.await_suspend(0);
      CHECK(false);
    } catch (const universal_ble::PluginGone &) {
      CHECK(shutting_down);
      CHECK(!lease.Held());
    } catch (const std::runtime_error &) {
      CHECK(!shutting_down);
      CHECK(lease.Held());
      CHECK(!tracker.IsIdle());
    }
  }

  return 0;
}
