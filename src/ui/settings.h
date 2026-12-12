#pragma once

#include <windows.h>

#include <map>
#include <string>
#include <vector>

#include "core/appsettings.h"

namespace feather {

struct SettingsResult {
  AppSettings settings;
  std::map<std::string, std::string> keys;
  std::vector<std::string> removed_key_ids;
};

bool ShowSettingsDialog(HWND parent, HINSTANCE instance, const AppSettings& current, SettingsResult* result);

}  // namespace feather