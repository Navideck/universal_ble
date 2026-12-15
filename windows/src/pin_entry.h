#pragma once

#include <winrt/base.h>

namespace universal_ble {

// Shows a window that asks the user for the pairing PIN, and returns what was
// typed once it closes. Empty when the window could not be shown.
winrt::hstring ask_for_pairing_pin();

}  // namespace universal_ble
