#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace universal_ble {

// The Bluetooth address of a deviceId: "xx:xx:xx:xx:xx:xx" in either case.
// Nothing when `device_id` is not one.
//
// Free of flutter/winrt types so it can be unit tested without a Flutter
// engine (see windows/test/device_address_test.cpp).
[[nodiscard]] inline std::optional<uint64_t>
parse_mac_address(std::string_view device_id) {
  constexpr size_t kOctets = 6;
  if (device_id.size() != kOctets * 3 - 1) {
    return std::nullopt;
  }
  uint64_t address = 0;
  for (size_t octet = 0; octet < kOctets; ++octet) {
    const size_t at = octet * 3;
    if (octet > 0 && device_id[at - 1] != ':') {
      return std::nullopt;
    }
    uint8_t value = 0;
    const char *first = device_id.data() + at;
    const auto [end, error] = std::from_chars(first, first + 2, value, 16);
    if (error != std::errc{} || end != first + 2) {
      return std::nullopt;
    }
    address = (address << 8) | value;
  }
  return address;
}

}  // namespace universal_ble
