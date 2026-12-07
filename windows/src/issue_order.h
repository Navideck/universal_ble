#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

#include "address_cleanup_gate.h"

namespace universal_ble {

// Keeps the GATT requests to one device in the order the app made them.
//
// Requests arrive on the platform thread in call order. One whose
// characteristic is cached, with nothing before it still waiting, is issued
// there and then. Any other continues on the thread pool, where requests can
// finish their waits in any order. A Turn is taken on the platform thread;
// the request then waits until every request before it has been issued, or
// has failed, before issuing its own.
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
      std::lock_guard lock(mutex);
      // A request that failed before its turn, timed out for one, no longer
      // waits: its event is released now, not once the requests before it
      // are out, so a stalled request does not hold one per later failure.
      waiting.erase(ticket);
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
    [[nodiscard]] std::shared_ptr<const Event> Pending() const {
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

  // A turn that is due at once gets no event: requests usually find the
  // device idle, and this keeps them free of a kernel object each.
  [[nodiscard]] Turn Take() {
    std::lock_guard lock(state_->mutex);
    const auto ticket = state_->next;
    if (ticket == state_->released) {
      ++state_->next;
      return Turn(state_, ticket, nullptr);
    }
    // Created before the ticket is taken: a ticket taken without a Turn
    // would hold up every request after it. An event that could not be
    // created would read as set and let this request pass those before it,
    // so the request fails instead.
    auto turn = std::make_shared<Event>();
    if (turn->handle() == nullptr) {
      throw std::runtime_error("Could not create the request's turn event");
    }
    state_->waiting.emplace(ticket, turn);
    ++state_->next;
    return Turn(state_, ticket, std::move(turn));
  }

private:
  std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace universal_ble
