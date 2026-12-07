#pragma once

#include <windows.h>

#include <flutter/plugin_registrar_windows.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace universal_ble {

// Runs functions on the platform thread, posted from any thread, through a
// message to the Flutter window. Functions posted before the window's first
// message wait for it. Shutdown drops the queued functions and refuses new
// ones; call it before anything they use is destroyed.
class UniversalBleUiThreadHandler {
public:
  explicit UniversalBleUiThreadHandler(
      flutter::PluginRegistrarWindows *registrar)
      : registrar_(registrar) {
    window_proc_id_ = registrar_->RegisterTopLevelWindowProcDelegate(
        [this](HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
          return HandleWindowMessage(hwnd, message, wparam, lparam);
        });
  }

  ~UniversalBleUiThreadHandler() { Shutdown(); }

  UniversalBleUiThreadHandler(const UniversalBleUiThreadHandler &) = delete;
  UniversalBleUiThreadHandler &operator=(const UniversalBleUiThreadHandler &) =
      delete;

  void Post(std::function<void()> &&func) {
    {
      std::lock_guard lock(mutex_);
      if (!accepting_) {
        return;
      }
      queued_.push_back(std::move(func));
    }
    Notify();
  }

  void Shutdown() {
    {
      std::lock_guard lock(mutex_);
      if (!accepting_) {
        return;
      }
      accepting_ = false;
      queued_.clear();
    }
    registrar_->UnregisterTopLevelWindowProcDelegate(window_proc_id_);
  }

private:
  static constexpr UINT kWmCallQueuedFunctions = WM_APP + 0x1d7;

  void Notify() {
    const HWND window = hwnd_.load();
    if (window != nullptr) {
      PostMessage(window, kWmCallQueuedFunctions, 0,
                  reinterpret_cast<LPARAM>(this));
    }
  }

  std::optional<LRESULT> HandleWindowMessage(HWND hwnd, UINT message,
                                             WPARAM, LPARAM lparam) {
    if (hwnd_.load() == nullptr) {
      hwnd_.store(hwnd);
      Notify();  // Runs what was posted before the window was known.
    }
    if (message == kWmCallQueuedFunctions &&
        lparam == reinterpret_cast<LPARAM>(this)) {
      std::vector<std::function<void()>> queued;
      {
        std::lock_guard lock(mutex_);
        if (!accepting_) {
          return std::nullopt;
        }
        std::swap(queued_, queued);
      }
      for (auto &func : queued) {
        func();
      }
    }
    return std::nullopt;
  }

  flutter::PluginRegistrarWindows *registrar_;
  int window_proc_id_ = 0;
  std::atomic<HWND> hwnd_{nullptr};
  std::vector<std::function<void()>> queued_;
  std::mutex mutex_;
  bool accepting_ = true;
};

}  // namespace universal_ble
