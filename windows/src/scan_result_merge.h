#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>

namespace universal_ble {

// Determines whether the scan result is connectable. On Windows, a scan
// response always reports IsConnectable == false; it inherits connectability
// if the device was already seen advertising connectably.
//
// An advertisement whose connectability could not be read carries no value
// (see BluetoothLeWatcherReceived), and unknown stays unknown: the caller keeps
// the field null instead of inventing a state, so `connectableOnly` does not
// drop devices the host cannot classify. A scan response for a device already
// heard connectable still resolves to connectable, because that answer comes
// from what the scan already heard rather than from the packet.
inline std::optional<bool> DeriveConnectableState(
    const std::optional<bool> is_connectable, const bool is_scan_response,
    const bool address_heard_connectable) {
  if (is_connectable.value_or(false) ||
      (is_scan_response && address_heard_connectable)) {
    return true;
  }
  return is_connectable;
}

// Where a device is in waiting for its first scan response during one scan.
enum class ScanResponseWait {
  kNone,  // not seen yet
  kHeld,  // first advertisement held back, waiting for the scan response
  kDone,  // scan response arrived or the wait ran out; report everything
};

struct ScanResponseStep {
  ScanResponseWait state;
  bool report;       // report this packet now
  bool start_timer;  // start the wait for the scan response
};

// Only the first advertisement of a device that accepts scan requests is
// held, and only once per scan: a device whose scan response never comes is
// reported when the wait runs out and not held again. A scan response ends
// the wait and is reported, merged with what was held.
inline ScanResponseStep NextScanResponseWait(ScanResponseWait state,
                                             bool is_scan_response,
                                             bool expects_scan_response) {
  if (is_scan_response) {
    return {ScanResponseWait::kDone, true, false};
  }
  switch (state) {
  case ScanResponseWait::kNone:
    if (expects_scan_response) {
      return {ScanResponseWait::kHeld, false, true};
    }
    return {ScanResponseWait::kDone, true, false};
  case ScanResponseWait::kHeld:
    return {ScanResponseWait::kHeld, false, false};
  case ScanResponseWait::kDone:
  default:
    return {ScanResponseWait::kDone, true, false};
  }
}

// A shortened name does not replace the complete one: a packet's name is
// taken unless the name already known is longer. A length of zero means no
// name.
inline bool TakesName(std::size_t known_length, std::size_t packet_length) {
  return packet_length > 0 && known_length <= packet_length;
}

// A packet replaces the lists it carries and keeps the others. A list that
// is null or empty is not carried.
template <typename List>
void ReplaceIfCarried(List &stored, const List *carried) {
  if (carried != nullptr && !carried->empty()) {
    stored = *carried;
  }
}

// The lists of a device, from those of its latest advertisement and its
// latest scan response, which carry different parts of the device's data:
// the advertisement's lists, plus the scan response's entries they lack. On a
// service-data UUID in both, the advertisement's data is kept.
// `same_manufacturer_data(a, b)` says whether two entries are the same.
//
// `Lists` has `services` and `manufacturer_data` sequences and a
// `service_data` map, as AdvertisedLists does.
template <typename Lists, typename SameManufacturerData>
Lists MergeAdvertisedLists(const Lists &advertisement,
                           const Lists &scan_response,
                           SameManufacturerData same_manufacturer_data) {
  Lists merged = advertisement;
  for (const auto &service : scan_response.services) {
    if (std::find(merged.services.begin(), merged.services.end(), service) ==
        merged.services.end()) {
      merged.services.push_back(service);
    }
  }
  // insert keeps an existing key's value.
  merged.service_data.insert(scan_response.service_data.begin(),
                             scan_response.service_data.end());
  for (const auto &entry : scan_response.manufacturer_data) {
    if (std::none_of(merged.manufacturer_data.begin(),
                     merged.manufacturer_data.end(),
                     [&](const auto &existing) {
                       return same_manufacturer_data(existing, entry);
                     })) {
      merged.manufacturer_data.push_back(entry);
    }
  }
  return merged;
}

}  // namespace universal_ble
