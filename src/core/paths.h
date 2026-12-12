#pragma once

#include <string>

namespace feather {

// %APPDATA%\Feather unless FEATHER_HOME overrides it. The directory is created on first use.
std::wstring FeatherHome();
std::wstring SessionsDir();
std::wstring SessionDir(const std::string& id);
std::wstring ConfigPath();
std::wstring SettingsPath();
std::wstring AuthPath();
std::wstring WorkspacesDir();
std::wstring DefaultWorkspace(const std::string& id);
std::wstring DefaultWorkingDir();
std::wstring DataFilePath(const std::string& name);

// Opens a folder in Explorer. Used by the Help/Reveal menu entries.
void RevealInExplorer(const std::wstring& path);

}  // namespace feather