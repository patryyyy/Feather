#pragma once

#include <windows.h>

#include <string>

#include "core/config.h"

namespace feather {

struct SettingsResult {
  Config config;
  std::string new_key;
  bool clear_key = false;
};

bool ShowSettingsDialog(HWND parent, SettingsResult* result);

}  // namespace feather