#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace universal_ble {

// Lets a new connection to an address wait until every close of an earlier
// connection to that address has finished. Old GATT objects can deny the new
// connection's lookups until they are closed.
//
// A close holds a Reservation for as long as it runs. The address is closing
// while any reservation for it is alive; reservations are released from any
// thread. Reserve and Released require the caller's lock, so that
// taking a reservation is atomic with removing the connection it belongs to.
class AddressCleanupGate {
public:
  using Reservation = std::shared_ptr<void>;

  // A manual-reset event, set once every reservation of one closing period
  // has been released.
  class Signal {
  public:
    Signal() : handle_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~Signal() {
      if (handle_ != nullptr) {
        CloseHandle(handle_);
      }
    }
    Signal(const Signal &) = delete;
    Signal &operator=(const Signal &) = delete;

    // nullptr when the event could not be created: nothing can wait on it, so
    // a caller fails instead of waiting.
    [[nodiscard]] HANDLE handle() const { return handle_; }
    // An event that could not be created counts as set, so nothing waits on
    // it forever. IssueOrder's Pending and Turn use this.
    [[nodiscard]] bool IsSet() const {
      return handle_ == nullptr ||
             WaitForSingleObject(handle_, 0) == WAIT_OBJECT_0;
    }
    void Set() const {
      if (handle_ != nullptr) {
        SetEvent(handle_);
      }
    }

  private:
    HANDLE handle_;
  };

  [[nodiscard]] Reservation Reserve(uint64_t address) {
    // Forget addresses whose closes have all finished, so addresses that are
    // never connected again do not accumulate.
    for (auto it = closing_.begin(); it != closing_.end();) {
      if (it->first != address && it->second.reservation.expired()) {
        it = closing_.erase(it);
      } else {
        ++it;
      }
    }
    auto &slot = closing_[address];
    if (auto existing = slot.reservation.lock()) {
      return existing;
    }
    auto released = std::make_shared<Signal>();
    Reservation reservation = std::make_shared<Releaser>(released);
    slot = {reservation, std::move(released)};
    return reservation;
  }

  // The signal of the address's closing period, or nullptr when it is not
  // closing. Holding the result keeps the event valid.
  [[nodiscard]] std::shared_ptr<const Signal> Released(uint64_t address) {
    const auto it = closing_.find(address);
    if (it == closing_.end()) {
      return nullptr;
    }
    if (it->second.reservation.expired()) {
      closing_.erase(it);
      return nullptr;
    }
    return it->second.released;
  }

  // For tests only: how many addresses the gate remembers.
  [[nodiscard]] size_t TrackedAddresses() const { return closing_.size(); }

private:
  // What a Reservation holds: sets the signal once its last copy is gone.
  struct Releaser {
    std::shared_ptr<const Signal> released;
    ~Releaser() { released->Set(); }
  };

  struct Slot {
    std::weak_ptr<void> reservation;
    std::shared_ptr<const Signal> released;
  };
  std::unordered_map<uint64_t, Slot> closing_;
};

}  // namespace universal_ble
