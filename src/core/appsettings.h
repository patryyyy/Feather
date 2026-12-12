#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/json.h"
#include "core/config.h"

namespace feather {

struct ModelSpec {
  std::string id;
  std::string name;
  int64_t context_window = 128000;
  std::vector<std::string> reasoning_levels;

  static ModelSpec FromJson(const Json& value);
  Json ToJson() const;
};

struct ProviderSpec {
  std::string id;
  std::string name;
  std::string protocol = "openai-chat";
  std::string base_url;
  std::string api_key_env;
  std::vector<ModelSpec> models;

  static ProviderSpec FromJson(const Json& value);
  Json ToJson() const;
};

struct WorkspaceSpec {
  std::string id;
  std::string name;
  std::string path;

  static WorkspaceSpec FromJson(const Json& value);
  Json ToJson() const;
};

struct AppSettings {
  std::vector<ProviderSpec> providers;
  std::vector<WorkspaceSpec> workspaces;
  std::string selected_workspace;
  bool show_reasoning = true;
  bool stream = true;
  bool compaction_enabled = false;
  int bash_timeout_s = 120;
  int stream_idle_timeout_ms = 300000;

  static AppSettings Load(const std::wstring& path);
  bool Save(const std::wstring& path) const;

  ProviderSpec* FindProvider(const std::string& id);
  const ProviderSpec* FindProvider(const std::string& id) const;
  ModelSpec* FindModel(const std::string& provider_id, const std::string& model_id);
  const ModelSpec* FindModel(const std::string& provider_id, const std::string& model_id) const;
  WorkspaceSpec* FindWorkspace(const std::string& id);
  const WorkspaceSpec* FindWorkspace(const std::string& id) const;
  WorkspaceSpec* FindWorkspaceByPath(const std::string& path);
  const WorkspaceSpec* FindWorkspaceByPath(const std::string& path) const;

  void Normalize();
  bool HasModels() const;
  std::string EnsureDefaultWorkspace();
};

std::vector<std::string> DefaultReasoningLevels();
std::string DefaultProtocol();
std::string ProtocolLabel(const std::string& protocol);

Config BuildSessionConfig(const AppSettings& app, const ProviderSpec& provider, const ModelSpec& model,
                          const std::string& reasoning, const WorkspaceSpec& workspace);
void ApplyProviderToConfig(const ProviderSpec& provider, const ModelSpec& model, const std::string& reasoning,
                           Config* config);

}  // namespace feather