#pragma once

#include <string>
#include <vector>

#include "common/json.h"

namespace feather {

struct Config {
  std::string model = "gpt-6-astra";
  std::string model_id;
  std::string provider_id;
  std::string workspace_id;
  std::string api_base = "https://api.openai.com/v1";
  std::string provider = "openai-responses";
  std::string api_key_env = "OPENAI_API_KEY";
  std::string auth = "auto";
  bool stream = true;
  bool prompt_cache_key = true;
  std::string reasoning_effort = "high";
  std::vector<std::string> reasoning_levels;
  std::string reasoning_summary;
  std::string service_tier;
  int64_t max_output_tokens = 0;
  bool parallel_tool_calls = true;
  bool keep_reasoning_items = true;
  std::string workdir;
  int bash_timeout_s = 120;
  int tool_output_max_chars = 40000;
  bool status_line = true;
  int max_turns = 1000;
  double max_cost_usd = 0.0;
  int64_t context_window = 0;
  int stream_idle_timeout_ms = 300000;
  int request_max_retries = 3;
  int stream_max_retries = 3;
  bool unbounded_connection_retries = true;
  std::string send_reasoning = "auto";
  bool compaction_enabled = false;
  int64_t compaction_threshold = 0;
  int64_t keep_recent_tokens = 8000;
  bool show_reasoning = true;

  static Config FromJson(const Json& value);
  Json ToJson() const;
  static Config Load(const std::wstring& path);
  bool Save(const std::wstring& path) const;
  std::string ProviderLabel() const;
};

std::vector<std::string> KnownModels();
std::vector<std::string> KnownProviders();
std::vector<std::string> ReasoningEfforts();

bool SaveApiKey(const std::string& key);
bool LoadApiKey(std::string* key);
void ClearApiKey();
bool SaveProviderKey(const std::string& provider_id, const std::string& key);
bool LoadProviderKey(const std::string& provider_id, std::string* key);
void ClearProviderKey(const std::string& provider_id);
std::vector<std::string> ProviderKeyIds();
std::string ResolveApiKey(const Config& config);

}  // namespace feather