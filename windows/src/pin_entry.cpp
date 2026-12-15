#include "pin_entry.h"

#include <windows.h>

#include <iterator>

#include "helper/universal_ble_logger.h"

namespace universal_ble {
namespace {

struct Rect {
  int x;
  int y;
  int width;
  int height;
};

constexpr WORD kOkButtonId = 1;
constexpr WORD kEditId = 4;
constexpr Rect kWindowRect{150, 150, 450, 260};
constexpr Rect kEditRect{50, 40, 320, 40};
constexpr Rect kOkButtonRect{50, 100, 320, 40};

// The dialog's state. One dialog runs at a time, on the thread that asked.
HWND edit_handle = nullptr;
wchar_t entered_pin[16];

HMENU ControlId(WORD id) {
  return reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id));
}

LRESULT CALLBACK PinWindowProc(HWND hwnd, UINT msg, WPARAM w_param,
                               LPARAM l_param) {
  switch (msg) {
    case WM_CREATE:
      edit_handle = CreateWindowW(
          L"Edit", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER,
          kEditRect.x, kEditRect.y, kEditRect.width, kEditRect.height, hwnd,
          ControlId(kEditId), nullptr, nullptr);
      CreateWindowW(L"Button", L"OK", WS_CHILD | WS_VISIBLE | BS_FLAT,
                    kOkButtonRect.x, kOkButtonRect.y, kOkButtonRect.width,
                    kOkButtonRect.height, hwnd, ControlId(kOkButtonId), nullptr,
                    nullptr);
      break;
    case WM_COMMAND:
      if (LOWORD(w_param) == kOkButtonId) {
        GetWindowTextW(edit_handle, entered_pin,
                       static_cast<int>(std::size(entered_pin)));
        DestroyWindow(hwnd);
      }
      break;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      break;
    case WM_DESTROY:
      PostQuitMessage(0);
      break;
    default:
      return DefWindowProcW(hwnd, msg, w_param, l_param);
  }
  return 0;
}

}  // namespace

winrt::hstring ask_for_pairing_pin() {
  entered_pin[0] = L'\0';
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW window_class{};
  window_class.lpszClassName = L"JRH.MainWindow";
  window_class.hInstance = instance;
  window_class.hbrBackground = GetSysColorBrush(COLOR_BTNHIGHLIGHT);
  window_class.lpfnWndProc = PinWindowProc;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassW(&window_class)) {
    UniversalBleLogger::LogError(
        "PinPairDialog: failed to register window class");
    return L"";
  }

  const HWND hwnd = CreateWindowW(
      window_class.lpszClassName, L"PIN",
      (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MINIMIZEBOX &
       ~WS_MAXIMIZEBOX) |
          WS_VISIBLE,
      kWindowRect.x, kWindowRect.y, kWindowRect.width, kWindowRect.height,
      nullptr, nullptr, instance, nullptr);
  if (hwnd == nullptr) {
    UniversalBleLogger::LogError("PinPairDialog: failed to create window");
    UnregisterClassW(window_class.lpszClassName, instance);
    return L"";
  }
  SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
  ShowWindow(hwnd, SW_SHOW);

  const HFONT font = CreateFontW(
      36, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
      DEFAULT_PITCH | FF_SWISS, L"Arial");
  SendMessageW(edit_handle, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  if (msg.wParam != 0) {
    UniversalBleLogger::LogWarning("PinPairDialog: got an invalid result");
  }

  DeleteObject(font);
  DestroyWindow(hwnd);
  UnregisterClassW(window_class.lpszClassName, instance);
  edit_handle = nullptr;
  return winrt::hstring(entered_pin);
}

}  // namespace universal_ble
