#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common/json.h"
#include "core/config.h"

namespace feather {

struct Meta {
  int turn = 0;
  int model_calls = 0;
  int bash_calls = 0;
  int tool_calls = 0;
  int transcript_edits = 0;
  int64_t input_tokens = 0;
  int64_t cached_tokens = 0;
  int64_t cache_write_tokens = 0;
  int64_t output_tokens = 0;
  int64_t reasoning_tokens = 0;
  double cost_usd = 0.0;
  bool cost_known = true;
  int64_t last_context_tokens = 0;
  double elapsed_s = 0.0;
  std::string status = "idle";
  std::string auth = "none";
  std::string session_id;
  std::string transcript_sha;
  std::string finish_summary;
  int64_t created = 0;
  int64_t updated = 0;
};

struct SessionInfo {
  std::string id;
  std::string title;
  std::string cwd;
  std::string model;
  std::string provider;
  std::string workspace_id;
  std::string status;
  int64_t created = 0;
  int64_t updated = 0;
  double cost_usd = 0.0;
  int64_t input_tokens = 0;
  int64_t output_tokens = 0;
  bool valid = false;
};

std::string PromptTemplate();

class Session {
 public:
  std::string id;
  std::wstring dir;
  Config config;
  std::vector<Json> items;
  Meta meta;
  std::string title;
  std::string transcript_sha;

  bool Create(const Config& base_config, const std::string& working_dir_utf8);
  bool Load(const std::string& session_id);
  bool ReloadConfig();
  bool SaveConfig() const;
  bool SaveTranscript(bool accepted_by_api);
  bool SaveMeta();
  bool SaveInfo();

  bool LoadTranscriptFromDisk();
  bool LoadLastGood(std::vector<Json>* out) const;
  void RepairToolPairs();

  std::wstring Path(const std::wstring& relative) const;
  std::wstring OutputPath(int turn, int call) const;
  std::wstring LogDir() const;
  std::wstring StateDir() const;

  void Journal(const std::string& event, const Json& fields = Json::Object());
  void Log(const std::string& line);
  void Finish(const std::string& status, const std::string& summary);

  std::string StatusLine() const;
  SessionInfo Info() const;

  static std::vector<SessionInfo> List();
  static bool Delete(const std::string& session_id);
  static std::string ProbeTitle(const std::vector<Json>& items);
};

}  // namespace feather