#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>

#include "address_cleanup_gate.h"

namespace universal_ble {

// Keeps the GATT requests to one device in the order the app made them.
//
// Requests arrive on the platform thread in call order, but each looks its
// characteristic up on the thread pool first, and those lookups can finish
// in any order. A Turn is taken on the platform thread; the request then
// waits until every request before it has been issued, or has failed, before
// issuing its own. Lookups still overlap; only the WinRT requests are ordered.
//
// Thread-safe. Turns are used from any thread and may outlive the order.
class IssueOrder {
public:
  // Set once it is a request's turn.
  using Event = AddressCleanupGate::Signal;

private:
  struct State {
    std::mutex mutex;
    uint64_t next = 0;
    // Every request before this one is issued or has failed.
    uint64_t released = 0;
    // Finished requests at or after `released`.
    std::set<uint64_t> finished;
    // The turn events of requests after `released`.
    std::map<uint64_t, std::shared_ptr<Event>> waiting;

    void Finish(uint64_t ticket) {
      std::lock_guard<std::mutex> lock(mutex);
      finished.insert(ticket);
      while (finished.erase(released) > 0) {
        ++released;
        const auto it = waiting.find(released);
        if (it != waiting.end()) {
          it->second->Set();
          waiting.erase(it);
        }
      }
    }
  };

public:
  class Turn {
  public:
    Turn() = default;
    Turn(Turn &&other) noexcept
        : state_(std::move(other.state_)), ticket_(other.ticket_),
          turn_(std::move(other.turn_)) {}
    Turn &operator=(Turn &&other) noexcept {
      if (this != &other) {
        Issued();
        state_ = std::move(other.state_);
        ticket_ = other.ticket_;
        turn_ = std::move(other.turn_);
      }
      return *this;
    }
    Turn(const Turn &) = delete;
    Turn &operator=(const Turn &) = delete;
    ~Turn() { Issued(); }

    // The event to wait for, or nullptr when it is already this request's
    // turn. Holding the result keeps the event valid.
    std::shared_ptr<const Event> Pending() const {
      return turn_ && !turn_->IsSet() ? turn_ : nullptr;
    }

    // Lets the requests after this one go once every request before it is
    // out. Call right after issuing. A turn dropped without issuing, because
    // its request failed, does the same, so it never holds up the requests
    // after it, nor lets them pass one still waiting before it.
    void Issued() noexcept {
      if (const auto state = std::exchange(state_, nullptr)) {
        try {
          state->Finish(ticket_);
        } catch (...) {
          // Only a failed lock or allocation gets here; nothing to report it
          // with.
        }
      }
      turn_.reset();
    }

  private:
    friend class IssueOrder;
    Turn(std::shared_ptr<State> state, uint64_t ticket,
         std::shared_ptr<const Event> turn)
        : state_(std::move(state)), ticket_(ticket), turn_(std::move(turn)) {}

    std::shared_ptr<State> state_;
    uint64_t ticket_ = 0;
    std::shared_ptr<const Event> turn_;
  };

  Turn Take() {
    auto turn = std::make_shared<Event>();
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto ticket = state_->next++;
    if (ticket == state_->released) {
      turn->Set();
    } else {
      state_->waiting.emplace(ticket, turn);
    }
    return Turn(state_, ticket, std::move(turn));
  }

private:
  std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace universal_ble
