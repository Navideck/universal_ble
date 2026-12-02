#pragma once

#include <memory>
#include <utility>

#include "address_cleanup_gate.h"

namespace universal_ble {

// Keeps the GATT requests to one device in the order the app made them.
//
// Requests arrive on the platform thread in call order, but each looks its
// characteristic up on the thread pool first, and those lookups can finish
// in any order. A Turn is taken on the platform thread; the request then
// waits for the request before it to be issued, or to fail, before issuing
// its own. Lookups still overlap; only the WinRT requests are ordered.
//
// Take requires the caller's lock. Turns are used from any thread.
class IssueOrder {
public:
  // Set once a request has been issued or has failed.
  using Event = AddressCleanupGate::Signal;

  class Turn {
  public:
    Turn() = default;
    Turn(std::shared_ptr<const Event> previous,
         std::shared_ptr<const Event> own)
        : previous_(std::move(previous)), own_(std::move(own)) {}
    Turn(Turn &&other) noexcept = default;
    Turn &operator=(Turn &&other) noexcept {
      if (this != &other) {
        Issued();
        previous_ = std::move(other.previous_);
        own_ = std::move(other.own_);
      }
      return *this;
    }
    Turn(const Turn &) = delete;
    Turn &operator=(const Turn &) = delete;
    ~Turn() { Issued(); }

    // The request to wait for, or nullptr when it is already out. Holding
    // the result keeps its event valid.
    std::shared_ptr<const Event> Pending() const {
      return previous_ && !previous_->IsSet() ? previous_ : nullptr;
    }

    // Lets the next request go. Call right after issuing. A turn dropped
    // without issuing, because its request failed first, does the same, so
    // it never holds up the requests after it.
    void Issued() noexcept {
      if (own_) {
        own_->Set();
      }
      own_.reset();
      previous_.reset();
    }

  private:
    std::shared_ptr<const Event> previous_;
    std::shared_ptr<const Event> own_;
  };

  Turn Take() {
    auto own = std::make_shared<const Event>();
    return Turn(std::exchange(last_, own), own);
  }

private:
  std::shared_ptr<const Event> last_;
};

}  // namespace universal_ble
