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

}  // namespace

Config Config::FromJson(const Json& value) {
  Config cfg;
  if (!value.is_object()) return cfg;
  cfg.model = ReadString(value["model"], cfg.model);
  cfg.api_base = ReadString(value["api_base"], cfg.api_base);
  cfg.provider = ReadString(value["provider"], cfg.provider);
  cfg.api_key_env = ReadString(value["api_key_env"], cfg.api_key_env);
  cfg.auth = ReadString(value["auth"], cfg.auth);
  cfg.stream = ReadBool(value["stream"], cfg.stream);
  cfg.prompt_cache_key = ReadBool(value["prompt_cache_key"], cfg.prompt_cache_key);
  cfg.reasoning_effort = ReadString(value["reasoning_effort"], cfg.reasoning_effort);
  cfg.reasoning_summary = ReadString(value["reasoning_summary"], cfg.reasoning_summary);
  cfg.service_tier = ReadString(value["service_tier"], cfg.service_tier);
  cfg.max_output_tokens = ReadInt(value["max_output_tokens"], cfg.max_output_tokens);
  cfg.parallel_tool_calls = ReadBool(value["parallel_tool_calls"], cfg.parallel_tool_calls);
  cfg.keep_reasoning_items = ReadBool(value["keep_reasoning_items"], cfg.keep_reasoning_items);
  cfg.workdir = ReadString(value["workdir"], cfg.workdir);
  cfg.bash_timeout_s = static_cast<int>(ReadInt(value["bash_timeout_s"], cfg.bash_timeout_s));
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
  if (cfg.bash_timeout_s < 1) cfg.bash_timeout_s = 1;
  if (cfg.bash_timeout_s > 86400) cfg.bash_timeout_s = 86400;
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
  out["api_base"] = api_base;
  out["provider"] = provider;
  out["api_key_env"] = api_key_env;
  out["auth"] = auth;
  out["stream"] = stream;
  out["prompt_cache_key"] = prompt_cache_key;
  out["reasoning_effort"] = reasoning_effort;
  if (!reasoning_summary.empty()) out["reasoning_summary"] = reasoning_summary;
  if (!service_tier.empty()) out["service_tier"] = service_tier;
  if (max_output_tokens > 0) out["max_output_tokens"] = max_output_tokens;
  out["parallel_tool_calls"] = parallel_tool_calls;
  out["keep_reasoning_items"] = keep_reasoning_items;
  out["workdir"] = workdir;
  out["bash_timeout_s"] = bash_timeout_s;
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
  if (key.empty()) {
    ClearApiKey();
    return true;
  }
  DATA_BLOB plain;
  plain.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(key.data()));
  plain.cbData = static_cast<DWORD>(key.size());
  DATA_BLOB entropy;
  const char* extra = "Feather/v1";
  entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(extra));
  entropy.cbData = static_cast<DWORD>(std::strlen(extra));
  DATA_BLOB encrypted;
  if (!CryptProtectData(&plain, L"Feather API key", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                        &encrypted)) {
    return false;
  }
  Json root = Json::Object();
  root["api_key"] = Base64Encode(std::string(reinterpret_cast<char*>(encrypted.pbData), encrypted.cbData));
  root["scheme"] = "dpapi-user";
  LocalFree(encrypted.pbData);
  return WriteFileAtomic(AuthPath(), root.dump(1) + "\n");
}

bool LoadApiKey(std::string* key) {
  std::string raw;
  if (!ReadFile(AuthPath(), &raw)) return false;
  Json root = Json::Parse(raw, nullptr);
  std::string blob;
  if (!Base64Decode(root["api_key"].as_string(), &blob) || blob.empty()) return false;
  DATA_BLOB encrypted;
  encrypted.pbData = reinterpret_cast<BYTE*>(&blob[0]);
  encrypted.cbData = static_cast<DWORD>(blob.size());
  DATA_BLOB entropy;
  const char* extra = "Feather/v1";
  entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(extra));
  entropy.cbData = static_cast<DWORD>(std::strlen(extra));
  DATA_BLOB plain;
  if (!CryptUnprotectData(&encrypted, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
    return false;
  }
  key->assign(reinterpret_cast<char*>(plain.pbData), plain.cbData);
  LocalFree(plain.pbData);
  return true;
}

void ClearApiKey() {
  DeleteFileW(AuthPath().c_str());
}

std::string ResolveApiKey(const Config& config) {
  if (config.auth == "none") return std::string();
  std::string key;
  if (LoadApiKey(&key) && !key.empty()) return key;
  if (!config.api_key_env.empty()) {
    key = GetEnvUtf8(Utf8ToWide(config.api_key_env).c_str());
    if (!key.empty()) return key;
  }
  return std::string();
}

}  // namespace feather