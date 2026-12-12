#include "core/paths.h"

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>

#include "common/util.h"

namespace feather {
namespace {

std::wstring AppDataDir() {
  std::wstring override = Utf8ToWide(GetEnvUtf8(L"FEATHER_HOME"));
  if (!override.empty()) return override;
  wchar_t buffer[MAX_PATH];
  if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buffer))) {
    return PathJoin(buffer, L"Feather");
  }
  return PathJoin(Utf8ToWide(GetEnvUtf8(L"USERPROFILE")), L".feather");
}

}  // namespace

std::wstring FeatherHome() {
  std::wstring path = AppDataDir();
  EnsureDirectory(path);
  return path;
}

std::wstring SessionsDir() {
  std::wstring path = PathJoin(FeatherHome(), L"sessions");
  EnsureDirectory(path);
  return path;
}

std::wstring SessionDir(const std::string& id) {
  std::wstring safe = Utf8ToWide(id);
  for (wchar_t& c : safe) {
    if (c == L'/' || c == L'\\' || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' ||
        c == L'|' || c < 32) {
      c = L'_';
    }
  }
  return PathJoin(SessionsDir(), safe);
}

std::wstring ConfigPath() { return DataFilePath("config.json"); }
std::wstring SettingsPath() { return DataFilePath("settings.json"); }
std::wstring AuthPath() { return DataFilePath("auth.json"); }

std::wstring WorkspacesDir() {
  std::wstring path = PathJoin(FeatherHome(), L"workspaces");
  EnsureDirectory(path);
  return path;
}

std::wstring DefaultWorkspace(const std::string& id) {
  std::wstring path = PathJoin(WorkspacesDir(), Utf8ToWide(id));
  EnsureDirectory(path);
  return path;
}

std::wstring DefaultWorkingDir() {
  std::wstring home = Utf8ToWide(GetEnvUtf8(L"USERPROFILE"));
  if (!home.empty() && IsDirectory(home)) return home;
  return FeatherHome();
}

std::wstring DataFilePath(const std::string& name) { return PathJoin(FeatherHome(), Utf8ToWide(name)); }

void RevealInExplorer(const std::wstring& path) {
  std::wstring dir = path;
  if (!IsDirectory(dir)) dir = PathDirName(dir);
  if (dir.empty()) dir = FeatherHome();
  ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace feather