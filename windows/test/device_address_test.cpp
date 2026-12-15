#include "device_address.h"

#include <cstdint>
#include <iostream>
#include <optional>

using universal_ble::parse_mac_address;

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
  constexpr uint64_t kAddress = 0xAABBCCDDEEFF;

  // Either case, as Dart canonicalises to lower case but callers may not.
  CHECK(parse_mac_address("aa:bb:cc:dd:ee:ff") == kAddress);
  CHECK(parse_mac_address("AA:BB:CC:DD:EE:FF") == kAddress);
  CHECK(parse_mac_address("Aa:bB:cc:DD:ee:Ff") == kAddress);
  CHECK(parse_mac_address("00:00:00:00:00:00") == uint64_t{0});
  CHECK(parse_mac_address("01:02:03:04:05:06") == uint64_t{0x010203040506});

  // Anything else is not an address, rather than a partial or zero one.
  CHECK(!parse_mac_address("").has_value());
  CHECK(!parse_mac_address("garbage").has_value());
  CHECK(!parse_mac_address("aa:bb:cc:dd:ee").has_value());
  CHECK(!parse_mac_address("aa:bb:cc:dd:ee:ff:00").has_value());
  CHECK(!parse_mac_address("aabbccddeeff").has_value());
  CHECK(!parse_mac_address("aa-bb-cc-dd-ee-ff").has_value());
  CHECK(!parse_mac_address("aa:bb:cc:dd:ee:fg").has_value());
  CHECK(!parse_mac_address(" a:bb:cc:dd:ee:ff").has_value());
  CHECK(!parse_mac_address("+a:bb:cc:dd:ee:ff").has_value());
  CHECK(!parse_mac_address("aa:bb:cc:dd:ee:f ").has_value());
  // A Web Bluetooth token, which is never an address.
  CHECK(!parse_mac_address("pX3x9gKq0mJ2bFzR7wQyTA==").has_value());

  std::cout << "All device address cases passed" << std::endl;
  return 0;
}
