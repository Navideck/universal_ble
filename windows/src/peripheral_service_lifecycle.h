#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace universal_ble {

// Serializes asynchronous Windows peripheral service adds against RemoveService
// and ClearServices. Callers hold peripheral_mutex_ around every operation.
//
// An add snapshots the clear and removal generations when it begins. It may
// publish only if both generations are unchanged when it finishes; otherwise
// the service was removed or cleared while it was being built and must be
// disposed without entering the service map.
class PeripheralServiceLifecycle {
 public:
  struct AddToken {
    std::string service_id;
    uint64_t clears = 0;
    uint64_t removals = 0;
  };

  enum class AddOutcome {
    kPublish,
    kRemoved,
    kCleared,
  };

  AddToken beginAdd(std::string_view service_id) {
    const std::string key = Normalize(service_id);
    ++pending_adds_[key];
    ++active_adds_[key];
    return AddToken{key, clears_, removalGeneration(key)};
  }

  AddOutcome finishAdd(const AddToken &token) {
    const bool active =
        token.clears == clears_ &&
        token.removals == removalGeneration(token.service_id);
    if (active) {
      const auto active_add = active_adds_.find(token.service_id);
      if (active_add != active_adds_.end()) {
        if (--active_add->second == 0) {
          active_adds_.erase(active_add);
        }
      }
    }
    const auto pending = pending_adds_.find(token.service_id);
    if (pending != pending_adds_.end()) {
      if (--pending->second == 0) {
        pending_adds_.erase(pending);
      }
    }
    if (clears_ != token.clears) {
      return AddOutcome::kCleared;
    }
    if (removalGeneration(token.service_id) != token.removals) {
      return AddOutcome::kRemoved;
    }
    return AddOutcome::kPublish;
  }

  bool hasPendingAdd(std::string_view service_id) const {
    const auto active = active_adds_.find(Normalize(service_id));
    return active != active_adds_.end() && active->second != 0;
  }

  // Cancels every add for this UUID that began before this call.
  void cancelAdds(std::string_view service_id) {
    const std::string key = Normalize(service_id);
    ++removal_generations_[key];
    active_adds_.erase(key);
  }

  // Cancels every add that began before this call.
  void clearAdds() {
    ++clears_;
    active_adds_.clear();
  }

 private:
  static std::string Normalize(std::string_view service_id) {
    std::string key(service_id);
    for (char &character : key) {
      character = static_cast<char>(
          std::tolower(static_cast<unsigned char>(character)));
    }
    return key;
  }

  uint64_t removalGeneration(const std::string &key) const {
    const auto removal = removal_generations_.find(key);
    return removal == removal_generations_.end() ? 0 : removal->second;
  }

  uint64_t clears_ = 0;
  std::unordered_map<std::string, uint64_t> removal_generations_;
  std::unordered_map<std::string, std::size_t> pending_adds_;
  std::unordered_map<std::string, std::size_t> active_adds_;
};

}  // namespace universal_ble
