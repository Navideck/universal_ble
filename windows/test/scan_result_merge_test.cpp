// Unit tests for the pure scan decisions used by
// UniversalBlePlugin::PushScanResultLocked: connectability of scan responses
// and the wait for a device's first scan response.

#include "scan_result_merge.h"

#include <iostream>
#include <vector>

using universal_ble::ScanConnectability;
using universal_ble::NextScanResponseWait;
using universal_ble::ScanResponseWait;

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
  // Sparse advertisements and scan responses retain their own payload.
  std::vector<uint8_t> known_manufacturer_data{0x11};
  const std::vector<uint8_t> empty_data;
  const std::vector<uint8_t> new_data{0x22};
  CHECK(!universal_ble::UpdateScanManufacturerData<std::vector<uint8_t>>(
      known_manufacturer_data, nullptr));
  CHECK(known_manufacturer_data == std::vector<uint8_t>{0x11});
  CHECK(!universal_ble::UpdateScanManufacturerData(known_manufacturer_data,
                                                    &empty_data));
  CHECK(known_manufacturer_data == std::vector<uint8_t>{0x11});
  CHECK(universal_ble::UpdateScanManufacturerData(known_manufacturer_data,
                                                   &new_data));
  CHECK(known_manufacturer_data == new_data);

  // A scan response inherits the latest advertisement, including a change
  // from connectable to non-connectable or to unknown.
  ScanConnectability connectability;
  CHECK(connectability.Observe(std::nullopt, true) == std::nullopt);
  CHECK(connectability.Observe(true, false) == true);
  CHECK(connectability.Observe(false, true) == true);
  CHECK(connectability.Observe(false, false) == false);
  CHECK(connectability.Observe(false, true) == false);
  CHECK(connectability.Observe(std::nullopt, false) == std::nullopt);
  CHECK(connectability.Observe(false, true) == std::nullopt);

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

  return 0;
}
