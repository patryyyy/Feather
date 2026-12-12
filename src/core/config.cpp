#include "core/config.h"

#include <windows.h>
#include <wincrypt.h>

#include <cstring>

#include "common/util.h"
#include "core/paths.h"

namespace feather {
namespace {

std::string ReadString(const Json& value, const std::string& fallback) {
  return value.is_string() ? value.as_string() : fallback;
}

bool ReadBool(const Json& value, bool fallback) {
  return value.is_bool() ? value.as_bool() : fallback;
}

int64_t ReadInt(const Json& value, int64_t fallback) {
  return value.is_number() ? value.as_int64(fallback) : fallback;
}

double ReadDouble(const Json& value, double fallback) {
  return value.is_number() ? value.as_double(fallback) : fallback;
}

const char* kEntropy = "Feather/v1";

bool ProtectKey(const std::string& key, std::string* blob) {
  DATA_BLOB plain;
  plain.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(key.data()));
  plain.cbData = static_cast<DWORD>(key.size());
  DATA_BLOB entropy;
  entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
  entropy.cbData = static_cast<DWORD>(std::strlen(kEntropy));
  DATA_BLOB encrypted;
  if (!CryptProtectData(&plain, L"Feather API key", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                        &encrypted)) {
    return false;
  }
  blob->assign(reinterpret_cast<char*>(encrypted.pbData), encrypted.cbData);
  LocalFree(encrypted.pbData);
  return true;
}

bool UnprotectKey(const std::string& blob, std::string* key) {
  if (blob.empty()) return false;
  DATA_BLOB encrypted;
  encrypted.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()));
  encrypted.cbData = static_cast<DWORD>(blob.size());
  DATA_BLOB entropy;
  entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
  entropy.cbData = static_cast<DWORD>(std::strlen(kEntropy));
  DATA_BLOB plain;
  if (!CryptUnprotectData(&encrypted, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
    return false;
  }
  key->assign(reinterpret_cast<char*>(plain.pbData), plain.cbData);
  LocalFree(plain.pbData);
  return true;
}

Json ReadAuthRoot() {
  std::string raw;
  if (!ReadFile(AuthPath(), &raw)) return Json::Object();
  Json root = Json::Parse(raw, nullptr);
  return root.is_object() ? root : Json::Object();
}

bool WriteAuthRoot(const Json& root) {
  return WriteFileAtomic(AuthPath(), root.dump(1) + "\n");
}

}  // namespace

Config Config::FromJson(const Json& value) {
  Config cfg;
  if (!value.is_object()) return cfg;
  cfg.model = ReadString(value["model"], cfg.model);
  cfg.model_id = ReadString(value["model_id"], cfg.model_id);
  cfg.provider_id = ReadString(value["provider_id"], cfg.provider_id);
  cfg.workspace_id = ReadString(value["workspace_id"], cfg.workspace_id);
  cfg.api_base = ReadString(value["api_base"], cfg.api_base);
  cfg.provider = ReadString(value["provider"], cfg.provider);
  cfg.api_key_env = ReadString(value["api_key_env"], cfg.api_key_env);
  cfg.auth = ReadString(value["auth"], cfg.auth);
  cfg.stream = ReadBool(value["stream"], cfg.stream);
  cfg.prompt_cache_key = ReadBool(value["prompt_cache_key"], cfg.prompt_cache_key);
  cfg.reasoning_effort = ReadString(value["reasoning_effort"], cfg.reasoning_effort);
  if (value["reasoning_levels"].is_array()) {
    cfg.reasoning_levels.clear();
    for (const Json& level : value["reasoning_levels"].array_items()) {
      if (level.is_string() && !level.as_string().empty()) cfg.reasoning_levels.push_back(level.as_string());
    }
  }
  cfg.reasoning_summary = ReadString(value["reasoning_summary"], cfg.reasoning_summary);
  cfg.service_tier = ReadString(value["service_tier"], cfg.service_tier);
  cfg.max_output_tokens = ReadInt(value["max_output_tokens"], cfg.max_output_tokens);
  cfg.parallel_tool_calls = ReadBool(value["parallel_tool_calls"], cfg.parallel_tool_calls);
  cfg.keep_reasoning_items = ReadBool(value["keep_reasoning_items"], cfg.keep_reasoning_items);
  cfg.workdir = ReadString(value["workdir"], cfg.workdir);
  const Json& timeout = value.has("cmd_timeout_s") ? value["cmd_timeout_s"] : value["bash_timeout_s"];
  cfg.cmd_timeout_s = static_cast<int>(ReadInt(timeout, cfg.cmd_timeout_s));
  cfg.tool_output_max_chars = static_cast<int>(ReadInt(value["tool_output_max_chars"], cfg.tool_output_max_chars));
  cfg.status_line = ReadBool(value["status_line"], cfg.status_line);
  cfg.max_turns = static_cast<int>(ReadInt(value["max_turns"], cfg.max_turns));
  cfg.max_cost_usd = ReadDouble(value["max_cost_usd"], cfg.max_cost_usd);
  cfg.context_window = ReadInt(value["context_window"], cfg.context_window);
  cfg.stream_idle_timeout_ms =
      static_cast<int>(ReadInt(value["stream_idle_timeout_ms"], cfg.stream_idle_timeout_ms));
  cfg.request_max_retries = static_cast<int>(ReadInt(value["request_max_retries"], cfg.request_max_retries));
  cfg.stream_max_retries = static_cast<int>(ReadInt(value["stream_max_retries"], cfg.stream_max_retries));
  cfg.unbounded_connection_retries =
      ReadBool(value["unbounded_connection_retries"], cfg.unbounded_connection_retries);
  cfg.send_reasoning = ReadString(value["send_reasoning"], cfg.send_reasoning);
  cfg.show_reasoning = ReadBool(value["show_reasoning"], cfg.show_reasoning);
  const Json& compaction = value["compaction"];
  if (compaction.is_object()) {
    cfg.compaction_enabled = ReadBool(compaction["enabled"], cfg.compaction_enabled);
    cfg.compaction_threshold = ReadInt(compaction["threshold_tokens"], cfg.compaction_threshold);
    cfg.keep_recent_tokens = ReadInt(compaction["keep_recent_tokens"], cfg.keep_recent_tokens);
  }
  if (cfg.cmd_timeout_s < 1) cfg.cmd_timeout_s = 1;
  if (cfg.cmd_timeout_s > 86400) cfg.cmd_timeout_s = 86400;
  if (cfg.tool_output_max_chars < 1000) cfg.tool_output_max_chars = 1000;
  if (cfg.request_max_retries < 0) cfg.request_max_retries = 0;
  if (cfg.request_max_retries > 20) cfg.request_max_retries = 20;
  if (cfg.stream_max_retries < 0) cfg.stream_max_retries = 0;
  if (cfg.stream_max_retries > 20) cfg.stream_max_retries = 20;
  if (cfg.stream_idle_timeout_ms < 1000) cfg.stream_idle_timeout_ms = 1000;
  if (cfg.max_turns < 1) cfg.max_turns = 1;
  return cfg;
}

Json Config::ToJson() const {
  Json out = Json::Object();
  out["model"] = model;
  if (!model_id.empty()) out["model_id"] = model_id;
  if (!provider_id.empty()) out["provider_id"] = provider_id;
  if (!workspace_id.empty()) out["workspace_id"] = workspace_id;
  out["api_base"] = api_base;
  out["provider"] = provider;
  out["api_key_env"] = api_key_env;
  out["auth"] = auth;
  out["stream"] = stream;
  out["prompt_cache_key"] = prompt_cache_key;
  out["reasoning_effort"] = reasoning_effort;
  if (!reasoning_levels.empty()) {
    Json levels = Json::Array();
    for (const std::string& level : reasoning_levels) levels.push_back(level);
    out["reasoning_levels"] = levels;
  }
  if (!reasoning_summary.empty()) out["reasoning_summary"] = reasoning_summary;
  if (!service_tier.empty()) out["service_tier"] = service_tier;
  if (max_output_tokens > 0) out["max_output_tokens"] = max_output_tokens;
  out["parallel_tool_calls"] = parallel_tool_calls;
  out["keep_reasoning_items"] = keep_reasoning_items;
  out["workdir"] = workdir;
  out["cmd_timeout_s"] = cmd_timeout_s;
  out["tool_output_max_chars"] = tool_output_max_chars;
  out["status_line"] = status_line;
  out["max_turns"] = max_turns;
  if (max_cost_usd > 0) out["max_cost_usd"] = max_cost_usd;
  if (context_window > 0) out["context_window"] = context_window;
  out["stream_idle_timeout_ms"] = stream_idle_timeout_ms;
  out["request_max_retries"] = request_max_retries;
  out["stream_max_retries"] = stream_max_retries;
  out["unbounded_connection_retries"] = unbounded_connection_retries;
  out["send_reasoning"] = send_reasoning;
  out["show_reasoning"] = show_reasoning;
  Json compaction = Json::Object();
  compaction["enabled"] = compaction_enabled;
  if (compaction_threshold > 0) compaction["threshold_tokens"] = compaction_threshold;
  compaction["keep_recent_tokens"] = keep_recent_tokens;
  out["compaction"] = compaction;
  return out;
}

Config Config::Load(const std::wstring& path) {
  std::string raw;
  if (!ReadFile(path, &raw)) {
    return Config();
  }
  std::string error;
  Json value = Json::Parse(raw, &error);
  return Config::FromJson(value);
}

bool Config::Save(const std::wstring& path) const {
  return WriteFileAtomic(path, ToJson().dump(1) + "\n");
}

std::string Config::ProviderLabel() const {
  if (provider == "openai-chat") return "OpenAI Chat Completions";
  if (provider == "anthropic") return "Anthropic Messages";
  return "OpenAI Responses";
}

std::vector<std::string> KnownModels() {
  return {
      "gpt-6-astra", "gpt-6.2-astra", "gpt-6-sol", "gpt-6.2-sol", "gpt-6-luna", "gpt-5.6-sol", "gpt-5.6-terra",
      "claude-opus-5-5", "claude-sonnet-5-5", "claude-haiku-5-5", "claude-sonnet-4-5", "claude-opus-4-5",
      "gemini-4-carbon", "gemini-4-neon", "gemini-2.5-pro", "deepseek-v4-pro", "deepseek-v4.1-flash",
      "deepseek-chat", "deepseek-reasoner", "kimi-k3", "kimi-k2.7-code", "qwen3.8-max", "qwen3.8-flash",
      "glm-5.3", "glm-4.7", "minimax-m3", "grok-4.7", "grok-4", "gpt-oss-120b"};
}

std::vector<std::string> KnownProviders() { return {"openai-responses", "openai-chat", "anthropic"}; }

std::vector<std::string> ReasoningEfforts() { return {"none", "low", "medium", "high", "xhigh"}; }

bool SaveApiKey(const std::string& key) {
  Json root = ReadAuthRoot();
  if (key.empty()) {
    root.erase("api_key");
  } else {
    std::string blob;
    if (!ProtectKey(key, &blob)) return false;
    root["api_key"] = Base64Encode(blob);
  }
  root["scheme"] = "dpapi-user";
  return WriteAuthRoot(root);
}

bool LoadApiKey(std::string* key) {
  Json root = ReadAuthRoot();
  std::string blob;
  if (!Base64Decode(root["api_key"].as_string(), &blob) || blob.empty()) return false;
  return UnprotectKey(blob, key);
}

void ClearApiKey() {
  Json root = ReadAuthRoot();
  root.erase("api_key");
  if (root["keys"].is_object() && !root["keys"].size()) root.erase("keys");
  if (root.size() == 0) {
    DeleteFileW(AuthPath().c_str());
  } else {
    WriteAuthRoot(root);
  }
}

bool SaveProviderKey(const std::string& provider_id, const std::string& key) {
  if (provider_id.empty()) return false;
  Json root = ReadAuthRoot();
  if (!root["keys"].is_object()) root["keys"] = Json::Object();
  if (key.empty()) {
    root["keys"].erase(provider_id);
  } else {
    std::string blob;
    if (!ProtectKey(key, &blob)) return false;
    root["keys"][provider_id] = Base64Encode(blob);
  }
  root["scheme"] = "dpapi-user";
  return WriteAuthRoot(root);
}

bool LoadProviderKey(const std::string& provider_id, std::string* key) {
  Json root = ReadAuthRoot();
  std::string blob;
  if (root["keys"].is_object()) {
    if (!Base64Decode(root["keys"][provider_id].as_string(), &blob) || blob.empty()) {
      if (provider_id != "legacy") return false;
    }
  }
  if (blob.empty()) {
    // A migrated pre-registry key is available to the first provider only.
    if (!Base64Decode(root["api_key"].as_string(), &blob) || blob.empty()) return false;
  }
  return UnprotectKey(blob, key);
}

void ClearProviderKey(const std::string& provider_id) {
  if (provider_id.empty()) return;
  Json root = ReadAuthRoot();
  if (root["keys"].is_object()) root["keys"].erase(provider_id);
  if (provider_id == "legacy") root.erase("api_key");
  if (root["keys"].is_object() && root["keys"].size() == 0) root.erase("keys");
  if (root.size() == 0) {
    DeleteFileW(AuthPath().c_str());
  } else {
    WriteAuthRoot(root);
  }
}

std::vector<std::string> ProviderKeyIds() {
  std::vector<std::string> ids;
  Json root = ReadAuthRoot();
  if (root["keys"].is_object()) {
    for (const auto& item : root["keys"].object_items()) {
      if (!item.second.as_string().empty()) ids.push_back(item.first);
    }
  }
  return ids;
}

std::string ResolveApiKey(const Config& config) {
  if (config.auth == "none") return std::string();
  std::string key;
  if (!config.provider_id.empty()) {
    if (LoadProviderKey(config.provider_id, &key) && !key.empty()) return key;
  } else if (LoadApiKey(&key) && !key.empty()) {
    return key;
  }
  if (!config.api_key_env.empty()) {
    key = GetEnvUtf8(Utf8ToWide(config.api_key_env).c_str());
    if (!key.empty()) return key;
  }
  return std::string();
}

}  // namespace feather