#include "core/appsettings.h"

#include <algorithm>
#include <cstring>

#include "common/util.h"
#include "core/paths.h"

namespace feather {
namespace {

std::string ReadString(const Json& value, const std::string& fallback = "") {
  return value.is_string() ? value.as_string() : fallback;
}

int64_t ReadInt(const Json& value, int64_t fallback) {
  return value.is_number() ? value.as_int64(fallback) : fallback;
}

bool ReadBool(const Json& value, bool fallback) {
  return value.is_bool() ? value.as_bool() : fallback;
}

std::string PathKey(const std::string& path) {
  std::string key = path;
  for (char& c : key) {
    if (c == '/') c = '\\';
  }
  return ToLowerAscii(key);
}

std::vector<std::string> ReadLevels(const Json& value, const std::vector<std::string>& fallback) {
  std::vector<std::string> levels;
  if (value.is_array()) {
    for (const Json& item : value.array_items()) {
      if (!item.is_string()) continue;
      std::string level = Trim(item.as_string());
      if (!level.empty()) levels.push_back(level);
    }
  }
  return levels.empty() ? fallback : levels;
}

std::string PickReasoning(const std::vector<std::string>& levels, const std::string& requested) {
  if (levels.empty()) return requested;
  for (const std::string& level : levels) {
    if (level == requested) return requested;
  }
  return levels.front();
}

}  // namespace

std::vector<std::string> DefaultReasoningLevels() { return {"off", "low", "medium", "high"}; }

std::string DefaultProtocol() { return "openai-chat"; }

std::string ProtocolLabel(const std::string& protocol) {
  if (protocol == "openai-responses") return "OpenAI Responses";
  if (protocol == "anthropic") return "Anthropic Messages";
  if (protocol == "openai-chat") return "OpenAI Chat Completions";
  return protocol.empty() ? "OpenAI Chat Completions" : protocol;
}

ModelSpec ModelSpec::FromJson(const Json& value) {
  ModelSpec model;
  if (!value.is_object()) return model;
  model.id = ReadString(value["id"]);
  model.name = ReadString(value["name"]);
  if (model.name.empty()) model.name = model.id.empty() ? "model" : model.id;
  if (model.id.empty()) model.id = model.name;
  model.context_window = ReadInt(value["context_window"], model.context_window);
  if (model.context_window < 0) model.context_window = 0;
  model.reasoning_levels = ReadLevels(value["reasoning_levels"], DefaultReasoningLevels());
  return model;
}

Json ModelSpec::ToJson() const {
  Json out = Json::Object();
  out["id"] = id;
  out["name"] = name;
  out["context_window"] = context_window;
  Json levels = Json::Array();
  for (const std::string& level : reasoning_levels) levels.push_back(level);
  out["reasoning_levels"] = levels;
  return out;
}

ProviderSpec ProviderSpec::FromJson(const Json& value) {
  ProviderSpec provider;
  if (!value.is_object()) return provider;
  provider.id = ReadString(value["id"]);
  provider.name = ReadString(value["name"]);
  provider.protocol = ReadString(value["protocol"], DefaultProtocol());
  provider.base_url = ReadString(value["base_url"]);
  provider.api_key_env = ReadString(value["api_key_env"]);
  if (value["models"].is_array()) {
    for (const Json& item : value["models"].array_items()) provider.models.push_back(ModelSpec::FromJson(item));
  }
  if (provider.id.empty()) provider.id = NewId();
  if (provider.name.empty()) provider.name = "Provider";
  if (provider.protocol.empty()) provider.protocol = DefaultProtocol();
  return provider;
}

Json ProviderSpec::ToJson() const {
  Json out = Json::Object();
  out["id"] = id;
  out["name"] = name;
  out["protocol"] = protocol;
  out["base_url"] = base_url;
  if (!api_key_env.empty()) out["api_key_env"] = api_key_env;
  Json list = Json::Array();
  for (const ModelSpec& model : models) list.push_back(model.ToJson());
  out["models"] = list;
  return out;
}

WorkspaceSpec WorkspaceSpec::FromJson(const Json& value) {
  WorkspaceSpec workspace;
  if (!value.is_object()) return workspace;
  workspace.id = ReadString(value["id"]);
  workspace.name = ReadString(value["name"]);
  workspace.path = ReadString(value["path"]);
  if (workspace.id.empty()) workspace.id = NewId();
  if (workspace.name.empty()) workspace.name = "Workspace";
  return workspace;
}

Json WorkspaceSpec::ToJson() const {
  Json out = Json::Object();
  out["id"] = id;
  out["name"] = name;
  out["path"] = path;
  return out;
}

AppSettings AppSettings::Load(const std::wstring& path) {
  AppSettings app;
  std::string raw;
  if (ReadFile(path, &raw)) {
    Json root = Json::Parse(raw, nullptr);
    if (root.is_object()) {
      if (root["providers"].is_array()) {
        for (const Json& item : root["providers"].array_items()) app.providers.push_back(ProviderSpec::FromJson(item));
      }
      if (root["workspaces"].is_array()) {
        for (const Json& item : root["workspaces"].array_items()) app.workspaces.push_back(WorkspaceSpec::FromJson(item));
      }
      app.selected_workspace = ReadString(root["selected_workspace"]);
      const Json& general = root["general"];
      app.show_reasoning = ReadBool(general["show_reasoning"], app.show_reasoning);
      app.stream = ReadBool(general["stream"], app.stream);
      app.compaction_enabled = ReadBool(general["compaction"], app.compaction_enabled);
      const Json& timeout = general.has("cmd_timeout_s") ? general["cmd_timeout_s"] : general["bash_timeout_s"];
      app.cmd_timeout_s = static_cast<int>(ReadInt(timeout, app.cmd_timeout_s));
      app.stream_idle_timeout_ms =
          static_cast<int>(ReadInt(general["stream_idle_timeout_ms"], app.stream_idle_timeout_ms));
    }
  } else if (PathExists(ConfigPath())) {
    // A Feather 0.1 install kept one provider/model in config.json. Bring it into
    // the provider registry without inventing a provider the user did not have.
    Config legacy = Config::Load(ConfigPath());
    ProviderSpec provider;
    provider.id = NewId();
    provider.name = "Provider 1";
    provider.protocol = legacy.provider.empty() ? DefaultProtocol() : legacy.provider;
    provider.base_url = legacy.api_base;
    provider.api_key_env = legacy.api_key_env;
    ModelSpec model;
    model.id = NewId();
    model.name = legacy.model.empty() ? "model" : legacy.model;
    model.context_window = legacy.context_window > 0 ? legacy.context_window : 128000;
    model.reasoning_levels = DefaultReasoningLevels();
    if (legacy.reasoning_effort == "none") model.reasoning_levels.insert(model.reasoning_levels.begin(), "off");
    if (!legacy.reasoning_effort.empty()) {
      if (std::find(model.reasoning_levels.begin(), model.reasoning_levels.end(), legacy.reasoning_effort) ==
          model.reasoning_levels.end()) {
        model.reasoning_levels.push_back(legacy.reasoning_effort);
      }
    }
    provider.models.push_back(model);
    app.providers.push_back(provider);

    WorkspaceSpec workspace;
    workspace.id = NewId();
    workspace.name = "Workspace 1";
    workspace.path = legacy.workdir.empty() ? WideToUtf8(DefaultWorkspace("default")) : legacy.workdir;
    app.workspaces.push_back(workspace);
    app.selected_workspace = workspace.id;
    app.show_reasoning = legacy.show_reasoning;
    app.stream = legacy.stream;
    app.compaction_enabled = legacy.compaction_enabled;
    app.cmd_timeout_s = legacy.cmd_timeout_s;
    app.stream_idle_timeout_ms = legacy.stream_idle_timeout_ms;

    std::string key;
    if (LoadApiKey(&key) && !key.empty()) SaveProviderKey(provider.id, key);
  }

  if (app.cmd_timeout_s < 1) app.cmd_timeout_s = 1;
  if (app.cmd_timeout_s > 86400) app.cmd_timeout_s = 86400;
  if (app.stream_idle_timeout_ms < 1000) app.stream_idle_timeout_ms = 1000;
  app.Normalize();
  return app;
}

bool AppSettings::Save(const std::wstring& path) const {
  Json root = Json::Object();
  root["version"] = 2;
  Json provider_list = Json::Array();
  for (const ProviderSpec& provider : this->providers) provider_list.push_back(provider.ToJson());
  root["providers"] = provider_list;
  Json workspace_list = Json::Array();
  for (const WorkspaceSpec& workspace : this->workspaces) workspace_list.push_back(workspace.ToJson());
  root["workspaces"] = workspace_list;
  root["selected_workspace"] = selected_workspace;
  Json general = Json::Object();
  general["show_reasoning"] = show_reasoning;
  general["stream"] = stream;
  general["compaction"] = compaction_enabled;
  general["cmd_timeout_s"] = cmd_timeout_s;
  general["stream_idle_timeout_ms"] = stream_idle_timeout_ms;
  root["general"] = general;
  return WriteFileAtomic(path, root.dump(1) + "\n");
}

ProviderSpec* AppSettings::FindProvider(const std::string& id) {
  for (ProviderSpec& provider : providers) {
    if (provider.id == id) return &provider;
  }
  return nullptr;
}

const ProviderSpec* AppSettings::FindProvider(const std::string& id) const {
  for (const ProviderSpec& provider : providers) {
    if (provider.id == id) return &provider;
  }
  return nullptr;
}

ModelSpec* AppSettings::FindModel(const std::string& provider_id, const std::string& model_id) {
  ProviderSpec* provider = FindProvider(provider_id);
  if (!provider) return nullptr;
  for (ModelSpec& model : provider->models) {
    if (model.id == model_id) return &model;
  }
  for (ModelSpec& model : provider->models) {
    if (model.name == model_id) return &model;
  }
  return nullptr;
}

const ModelSpec* AppSettings::FindModel(const std::string& provider_id, const std::string& model_id) const {
  const ProviderSpec* provider = FindProvider(provider_id);
  if (!provider) return nullptr;
  for (const ModelSpec& model : provider->models) {
    if (model.id == model_id) return &model;
  }
  for (const ModelSpec& model : provider->models) {
    if (model.name == model_id) return &model;
  }
  return nullptr;
}

WorkspaceSpec* AppSettings::FindWorkspace(const std::string& id) {
  for (WorkspaceSpec& workspace : workspaces) {
    if (workspace.id == id) return &workspace;
  }
  return nullptr;
}

const WorkspaceSpec* AppSettings::FindWorkspace(const std::string& id) const {
  for (const WorkspaceSpec& workspace : workspaces) {
    if (workspace.id == id) return &workspace;
  }
  return nullptr;
}

WorkspaceSpec* AppSettings::FindWorkspaceByPath(const std::string& path) {
  const std::string key = PathKey(path);
  for (WorkspaceSpec& workspace : workspaces) {
    if (PathKey(workspace.path) == key) return &workspace;
  }
  return nullptr;
}

const WorkspaceSpec* AppSettings::FindWorkspaceByPath(const std::string& path) const {
  const std::string key = PathKey(path);
  for (const WorkspaceSpec& workspace : workspaces) {
    if (PathKey(workspace.path) == key) return &workspace;
  }
  return nullptr;
}

void AppSettings::Normalize() {
  for (ProviderSpec& provider : providers) {
    if (provider.id.empty()) provider.id = NewId();
    if (provider.name.empty()) provider.name = "Provider";
    if (provider.protocol.empty()) provider.protocol = DefaultProtocol();
    for (ModelSpec& model : provider.models) {
      if (model.id.empty()) model.id = NewId();
      if (model.name.empty()) model.name = "model";
      if (model.reasoning_levels.empty()) model.reasoning_levels = DefaultReasoningLevels();
    }
  }
  for (WorkspaceSpec& workspace : workspaces) {
    if (workspace.id.empty()) workspace.id = NewId();
    if (workspace.name.empty()) workspace.name = "Workspace";
  }
  if (workspaces.empty()) {
    WorkspaceSpec workspace;
    workspace.id = NewId();
    workspace.name = "Workspace 1";
    workspace.path = WideToUtf8(DefaultWorkspace("default"));
    workspaces.push_back(workspace);
  }
  if (selected_workspace.empty() || !FindWorkspace(selected_workspace)) {
    selected_workspace = workspaces.front().id;
  }
  // The closest thing to a default model: the first configured one. No provider
  // or model is invented here.
}

bool AppSettings::HasModels() const {
  for (const ProviderSpec& provider : providers) {
    if (!provider.models.empty()) return true;
  }
  return false;
}

std::string AppSettings::EnsureDefaultWorkspace() {
  if (!workspaces.empty() && FindWorkspace(selected_workspace)) return selected_workspace;
  if (!workspaces.empty()) {
    selected_workspace = workspaces.front().id;
    return selected_workspace;
  }
  WorkspaceSpec workspace;
  workspace.id = NewId();
  workspace.name = "Workspace 1";
  workspace.path = WideToUtf8(DefaultWorkspace("default"));
  workspaces.push_back(workspace);
  selected_workspace = workspace.id;
  return selected_workspace;
}

Config BuildSessionConfig(const AppSettings& app, const ProviderSpec& provider, const ModelSpec& model,
                          const std::string& reasoning, const WorkspaceSpec& workspace) {
  Config config;
  ApplyProviderToConfig(provider, model, reasoning, &config);
  config.workdir = workspace.path;
  config.workspace_id = workspace.id;
  config.show_reasoning = app.show_reasoning;
  config.stream = app.stream;
  config.compaction_enabled = app.compaction_enabled;
  config.cmd_timeout_s = app.cmd_timeout_s;
  config.stream_idle_timeout_ms = app.stream_idle_timeout_ms;
  return config;
}

void ApplyProviderToConfig(const ProviderSpec& provider, const ModelSpec& model, const std::string& reasoning,
                           Config* config) {
  config->provider_id = provider.id;
  config->model_id = model.id;
  config->provider = provider.protocol;
  config->api_base = provider.base_url;
  config->model = model.name;
  config->api_key_env = provider.api_key_env;
  config->context_window = model.context_window;
  config->reasoning_levels = model.reasoning_levels;
  config->reasoning_effort = PickReasoning(model.reasoning_levels, reasoning);
}

}  // namespace feather