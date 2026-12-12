// Unit tests for the pure scan decisions used by
// UniversalBlePlugin::PushScanResultLocked: connectability of scan responses,
// the wait for a device's first scan response, and how MergeScanPacket merges
// a device's packets.

#include "scan_result_merge.h"

#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

using universal_ble::DeriveConnectableState;
using universal_ble::MergeAdvertisedLists;
using universal_ble::NextScanResponseWait;
using universal_ble::ReplaceIfCarried;
using universal_ble::ScanResponseWait;
using universal_ble::TakesName;

namespace {

bool Check(bool condition, const char *expression, int line) {
  if (condition) {
    return true;
  }
  std::cerr << "CHECK failed at line " << line << ": " << expression
            << std::endl;
  return false;
}

// Stands in for AdvertisedLists: service UUIDs, service data by UUID, and
// manufacturer data as (company id, payload).
using ManufacturerData = std::pair<int, std::string>;
struct Lists {
  std::vector<std::string> services;
  std::map<std::string, std::string> service_data;
  std::vector<ManufacturerData> manufacturer_data;
};

bool SameManufacturerData(const ManufacturerData &a,
                          const ManufacturerData &b) {
  return a == b;
}

}  // namespace

#define CHECK(expression)                              \
  do {                                                 \
    if (!Check((expression), #expression, __LINE__)) { \
      return 1;                                        \
    }                                                  \
  } while (false)

int main() {
  // Connectability derivation:
  // Connectable advertisements report connectable.
  CHECK(DeriveConnectableState(/*is_connectable=*/true,
                               /*is_scan_response=*/false,
                               /*address_heard_connectable=*/false) == true);

  // Non-connectable advertisements (e.g. beacons) report non-connectable.
  CHECK(DeriveConnectableState(/*is_connectable=*/false,
                               /*is_scan_response=*/false,
                               /*address_heard_connectable=*/false) == false);

  // An answered scan request inherits connectable if heard connectable.
  CHECK(DeriveConnectableState(/*is_connectable=*/false,
                               /*is_scan_response=*/true,
                               /*address_heard_connectable=*/true) == true);

  // A scan response for an address never heard connectable reports
  // non-connectable.
  CHECK(DeriveConnectableState(/*is_connectable=*/false,
                               /*is_scan_response=*/true,
                               /*address_heard_connectable=*/false) == false);

  // An advertisement whose connectability could not be read stays unknown
  // instead of being reported as "not connectable": a concrete `false` would
  // make connectableOnly drop every device on an affected host (#373).
  CHECK(DeriveConnectableState(/*is_connectable=*/std::nullopt,
                               /*is_scan_response=*/false,
                               /*address_heard_connectable=*/false) ==
        std::nullopt);

  // Unknown also stays unknown when nothing in the cache can answer for it.
  CHECK(DeriveConnectableState(/*is_connectable=*/std::nullopt,
                               /*is_scan_response=*/true,
                               /*address_heard_connectable=*/false) ==
        std::nullopt);

  // A scan response with an unanswered flag still inherits connectability from
  // the cache: that answer comes from the cache, not from the packet.
  CHECK(DeriveConnectableState(/*is_connectable=*/std::nullopt,
                               /*is_scan_response=*/true,
                               /*address_heard_connectable=*/true) == true);

  // An unanswered scan response must not promote a device already known to be
  // non-connectable either.
  CHECK(DeriveConnectableState(/*is_connectable=*/std::nullopt,
                               /*is_scan_response=*/false,
                               /*address_heard_connectable=*/true) ==
        std::nullopt);

  // Waiting for the first scan response:
  // The first scannable advertisement is held and starts the wait.
  {
    const auto step = NextScanResponseWait(ScanResponseWait::kNone,
                                           /*is_scan_response=*/false,
                                           /*expects_scan_response=*/true);
    CHECK(step.state == ScanResponseWait::kHeld);
    CHECK(!step.report);
    CHECK(step.start_timer);
  }
  // Repeats while held stay held, without another wait.
  {
    const auto step = NextScanResponseWait(ScanResponseWait::kHeld, false, true);
    CHECK(step.state == ScanResponseWait::kHeld);
    CHECK(!step.report);
    CHECK(!step.start_timer);
  }
  // The scan response ends the wait and is reported.
  {
    const auto step = NextScanResponseWait(ScanResponseWait::kHeld, true, false);
    CHECK(step.state == ScanResponseWait::kDone);
    CHECK(step.report);
    CHECK(!step.start_timer);
  }
  // A scan response with nothing held is reported too.
  CHECK(NextScanResponseWait(ScanResponseWait::kNone, true, false).report);
  // An advertisement that gets no scan response is reported at once.
  {
    const auto step = NextScanResponseWait(ScanResponseWait::kNone, false, false);
    CHECK(step.state == ScanResponseWait::kDone);
    CHECK(step.report);
  }
  // Once the wait is over, a device is never held again in that scan.
  {
    const auto step = NextScanResponseWait(ScanResponseWait::kDone, false, true);
    CHECK(step.report);
    CHECK(!step.start_timer);
  }

  // Name: a packet's name is taken unless the known one is longer, so a
  // shortened name does not replace the complete one.
  CHECK(TakesName(/*known_length=*/0, /*packet_length=*/4));
  CHECK(TakesName(4, 4));
  CHECK(TakesName(4, 9));
  CHECK(!TakesName(9, 4));
  // A packet without a name keeps the known one, and no name stays no name.
  CHECK(!TakesName(9, 0));
  CHECK(!TakesName(0, 0));

  // A packet replaces only the lists it carries.
  {
    std::vector<std::string> stored{"a"};
    ReplaceIfCarried<std::vector<std::string>>(stored, nullptr);
    CHECK(stored == std::vector<std::string>{"a"});
    const std::vector<std::string> empty;
    ReplaceIfCarried(stored, &empty);
    CHECK(stored == std::vector<std::string>{"a"});
    const std::vector<std::string> carried{"b"};
    ReplaceIfCarried(stored, &carried);
    CHECK(stored == std::vector<std::string>{"b"});
  }

  // Services: the advertisement's, then the scan response's it lacks, each
  // once.
  {
    const Lists advertisement{{"a", "b"}, {}, {}};
    const Lists scan_response{{"b", "c", "c"}, {}, {}};
    const auto merged = MergeAdvertisedLists(advertisement, scan_response,
                                             SameManufacturerData);
    CHECK((merged.services == std::vector<std::string>{"a", "b", "c"}));
  }
  // Service data: the union, and the advertisement's data wins on a UUID in
  // both.
  {
    const Lists advertisement{{}, {{"a", "adv"}}, {}};
    const Lists scan_response{{}, {{"a", "rsp"}, {"b", "rsp"}}, {}};
    const auto merged = MergeAdvertisedLists(advertisement, scan_response,
                                             SameManufacturerData);
    CHECK(merged.service_data.size() == 2);
    CHECK(merged.service_data.at("a") == "adv");
    CHECK(merged.service_data.at("b") == "rsp");
  }
  // Manufacturer data: an entry already in the advertisement is not
  // repeated; a different payload for the same company is kept.
  {
    const Lists advertisement{{}, {}, {{0x59, "x"}}};
    const Lists scan_response{{}, {}, {{0x59, "x"}, {0x59, "y"}, {0x4c, "z"}}};
    const auto merged = MergeAdvertisedLists(advertisement, scan_response,
                                             SameManufacturerData);
    CHECK((merged.manufacturer_data ==
           std::vector<ManufacturerData>{{0x59, "x"}, {0x59, "y"},
                                         {0x4c, "z"}}));
  }
  // Either side alone is reported as it is.
  {
    const Lists only{{"a"}, {{"a", "d"}}, {{1, "m"}}};
    const Lists none{};
    const auto from_advertisement =
        MergeAdvertisedLists(only, none, SameManufacturerData);
    const auto from_scan_response =
        MergeAdvertisedLists(none, only, SameManufacturerData);
    for (const auto *merged : {&from_advertisement, &from_scan_response}) {
      CHECK(merged->services == only.services);
      CHECK(merged->service_data == only.service_data);
      CHECK(merged->manufacturer_data == only.manufacturer_data);
    }
  }

  return 0;
}
