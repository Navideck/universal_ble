#include "peripheral_service_lifecycle.h"

#include <iostream>

using universal_ble::PeripheralServiceLifecycle;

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

int main() {
  using Outcome = PeripheralServiceLifecycle::AddOutcome;

  {
    PeripheralServiceLifecycle lifecycle;
    const auto token = lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(lifecycle.hasPendingAdd("0000180A-0000-1000-8000-00805F9B34FB"));
    CHECK(lifecycle.finishAdd(token) == Outcome::kPublish);
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
  }

  {
    // removeService while addService is still building cancels that add, and
    // a later addService of the same UUID is not affected by the cancellation.
    PeripheralServiceLifecycle lifecycle;
    const auto cancelled = lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    lifecycle.cancelAdds("0000180A-0000-1000-8000-00805F9B34FB");
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    const auto replacement =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(lifecycle.finishAdd(cancelled) == Outcome::kRemoved);
    CHECK(lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(replacement) == Outcome::kPublish);
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
  }

  {
    // Cancellation is per UUID.
    PeripheralServiceLifecycle lifecycle;
    const auto removed =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    const auto kept = lifecycle.beginAdd("0000180f-0000-1000-8000-00805f9b34fb");
    lifecycle.cancelAdds("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.hasPendingAdd("0000180f-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(removed) == Outcome::kRemoved);
    CHECK(lifecycle.finishAdd(kept) == Outcome::kPublish);
  }

  {
    // One cancel covers every pending add for that UUID, and canceled adds
    // stop making removeService look like it has something to remove.
    PeripheralServiceLifecycle lifecycle;
    const auto first =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    const auto second =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    lifecycle.cancelAdds("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    lifecycle.cancelAdds("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(first) == Outcome::kRemoved);
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(second) == Outcome::kRemoved);
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
  }

  {
    // clearServices cancels every in-flight add, including additions begun
    // after an individual removal, while a later add can publish.
    PeripheralServiceLifecycle lifecycle;
    const auto first =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    lifecycle.cancelAdds("0000180a-0000-1000-8000-00805f9b34fb");
    const auto second =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    const auto other =
        lifecycle.beginAdd("0000180f-0000-1000-8000-00805f9b34fb");
    lifecycle.clearAdds();
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(!lifecycle.hasPendingAdd("0000180f-0000-1000-8000-00805f9b34fb"));
    const auto after_clear =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(first) == Outcome::kCleared);
    CHECK(lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(second) == Outcome::kCleared);
    CHECK(lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(lifecycle.finishAdd(other) == Outcome::kCleared);
    CHECK(lifecycle.finishAdd(after_clear) == Outcome::kPublish);
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
    CHECK(!lifecycle.hasPendingAdd("0000180f-0000-1000-8000-00805f9b34fb"));
  }

  {
    // Removing a published service only affects adds that began before it.
    PeripheralServiceLifecycle lifecycle;
    const auto published =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(lifecycle.finishAdd(published) == Outcome::kPublish);
    lifecycle.cancelAdds("0000180a-0000-1000-8000-00805f9b34fb");
    const auto next =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    CHECK(lifecycle.finishAdd(next) == Outcome::kPublish);
  }

  {
    // clearServices wins over a prior removeService for the same add.
    PeripheralServiceLifecycle lifecycle;
    const auto token =
        lifecycle.beginAdd("0000180a-0000-1000-8000-00805f9b34fb");
    lifecycle.cancelAdds("0000180a-0000-1000-8000-00805f9b34fb");
    lifecycle.clearAdds();
    CHECK(lifecycle.finishAdd(token) == Outcome::kCleared);
    CHECK(!lifecycle.hasPendingAdd("0000180a-0000-1000-8000-00805f9b34fb"));
  }

  std::cout << "All peripheral service lifecycle cases passed\n";
  return 0;
}
