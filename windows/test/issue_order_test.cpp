#include "issue_order.h"

#include <iostream>
#include <utility>

using universal_ble::IssueOrder;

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
  // The first request waits for nothing.
  {
    IssueOrder order;
    auto first = order.Take();
    CHECK(!first.Pending());
  }

  // A request waits for the one before it until that one is issued.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    const auto pending = second.Pending();
    CHECK(static_cast<bool>(pending));
    CHECK(!pending.IsSet());
    first.Issued();
    CHECK(pending.IsSet());
    CHECK(!second.Pending());
  }

  // Each request waits only for the one immediately before it.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    auto third = order.Take();
    first.Issued();
    CHECK(!second.Pending());
    CHECK(static_cast<bool>(third.Pending()));
    second.Issued();
    CHECK(!third.Pending());
  }

  // A request that fails before issuing, dropping its turn, releases the
  // request after it.
  {
    IssueOrder order;
    auto second = [&] {
      auto first = order.Take();
      return order.Take();
    }();
    CHECK(!second.Pending());
  }

  // A request that fails while an earlier one is still pending does not let
  // the request after it pass that earlier one.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    auto third = order.Take();
    second.Issued();  // Failed before issuing.
    const auto pending = third.Pending();
    CHECK(static_cast<bool>(pending));
    CHECK(!pending.IsSet());
    first.Issued();
    CHECK(pending.IsSet());
    CHECK(!third.Pending());
  }

  // Requests that finish out of order release the ones after them in order.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    auto third = order.Take();
    auto fourth = order.Take();
    third.Issued();
    second.Issued();
    CHECK(static_cast<bool>(fourth.Pending()));
    first.Issued();
    CHECK(!fourth.Pending());
  }

  // A turn may outlive the order it was taken from.
  {
    IssueOrder::Turn survivor;
    {
      IssueOrder order;
      auto first = order.Take();
      survivor = order.Take();
    }
    CHECK(!survivor.Pending());
    survivor.Issued();
  }

  // Issuing twice, and moving a turn, keep the chain intact.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    IssueOrder::Turn moved;
    moved = std::move(first);
    CHECK(static_cast<bool>(second.Pending()));
    moved.Issued();
    moved.Issued();
    CHECK(!second.Pending());
  }

  // Assigning over a turn that was never issued releases the request after
  // it.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    first = IssueOrder::Turn();
    CHECK(!second.Pending());
  }

  // A request that gives up while an earlier one is stalled releases its
  // event at once, and the requests after it still wait for the stalled one.
  {
    IssueOrder order;
    auto stalled = order.Take();
    std::weak_ptr<const IssueOrder::Event> event;
    {
      auto timed_out = order.Take();
      event = timed_out.Pending().event();
      CHECK(!event.expired());
    }
    CHECK(event.expired());
    auto next = order.Take();
    CHECK(static_cast<bool>(next.Pending()));
    stalled.Issued();
    CHECK(!next.Pending());
  }

  // A turn taken after every earlier request was issued does not wait.
  {
    IssueOrder order;
    order.Take().Issued();
    auto next = order.Take();
    CHECK(!next.Pending());
  }

  // Progress moves whenever a request ahead is issued or fails in order,
  // and not for a request that finishes while an earlier one still waits.
  {
    IssueOrder order;
    auto first = order.Take();
    auto second = order.Take();
    auto third = order.Take();
    auto fourth = order.Take();
    const auto pending = fourth.Pending();
    const auto start = pending.Progress();
    second.Issued();
    CHECK(pending.Progress() == start);
    first.Issued();
    CHECK(pending.Progress() == start + 2);
    CHECK(!pending.IsSet());
    third.Issued();
    CHECK(pending.IsSet());
  }

  std::cout << "issue_order_test passed" << std::endl;
  return 0;
}
