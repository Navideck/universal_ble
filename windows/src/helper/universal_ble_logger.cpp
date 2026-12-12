#include "universal_ble_logger.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <mutex>

namespace universal_ble {
namespace {

std::string GetCurrentTimestampString() {
  const auto now = std::chrono::system_clock::now();
  const auto time = std::chrono::system_clock::to_time_t(now);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      now.time_since_epoch()) %
                  1000;
  std::tm local{};
  localtime_s(&local, &time);
  char text[16] = {};
  std::snprintf(text, sizeof(text), "[%02d:%02d:%02d.%03d]", local.tm_hour,
                local.tm_min, local.tm_sec, static_cast<int>(ms.count()));
  return text;
}

}  // namespace

std::atomic<BleLogLevel> UniversalBleLogger::current_level_{BleLogLevel::kNone};

void UniversalBleLogger::SetLogLevel(BleLogLevel level) {
  current_level_.store(level, std::memory_order_relaxed);
}

BleLogLevel UniversalBleLogger::current_log_level() {
  return current_level_.load(std::memory_order_relaxed);
}

void UniversalBleLogger::LogError(const std::string &message) {
  if (Allows(BleLogLevel::kError))
    Write("ERROR", message);
}

void UniversalBleLogger::LogWarning(const std::string &message) {
  if (Allows(BleLogLevel::kWarning))
    Write("WARN", message);
}

void UniversalBleLogger::LogInfo(const std::string &message) {
  if (Allows(BleLogLevel::kInfo))
    Write("INFO", message);
}

void UniversalBleLogger::LogDebug(const std::string &message) {
  if (Allows(BleLogLevel::kDebug))
    Write("DEBUG", message);
}

void UniversalBleLogger::LogVerbose(const std::string &message) {
  if (Allows(BleLogLevel::kVerbose))
    Write("VERBOSE", message);
}

void UniversalBleLogger::LogDebugWithTimestamp(const std::string &message) {
  if (Allows(BleLogLevel::kDebug))
    Write("DEBUG", message, true);
}

void UniversalBleLogger::LogVerboseWithTimestamp(const std::string &message) {
  if (Allows(BleLogLevel::kVerbose))
    Write("VERBOSE", message, true);
}

bool UniversalBleLogger::Allows(BleLogLevel level) {
  const auto current_level = current_level_.load(std::memory_order_relaxed);
  return current_level != BleLogLevel::kNone &&
         static_cast<int>(level) <= static_cast<int>(current_level);
}

// Builds the whole line first and writes it in one piece, so lines logged
// from different threads at once do not interleave. Each line is flushed so
// it shows up at once, also when the process then crashes.
//
// The mutex is leaked on purpose: a worker that outlives the plugin can still
// log while the process exits, after function-local statics are destroyed.
void UniversalBleLogger::Write(std::string_view level,
                               const std::string &message,
                               const bool with_timestamp) {
  static auto *const mutex = new std::mutex();
  std::string line = "UniversalBle:";
  line += level;
  line += ' ';
  if (with_timestamp) {
    line += GetCurrentTimestampString();
    line += ' ';
  }
  line += message;
  line += '\n';
  std::lock_guard lock(*mutex);
  std::cout << line << std::flush;
}

}  // namespace universal_ble
