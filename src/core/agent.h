#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "common/json.h"
#include "common/winthread.h"
#include "core/config.h"
#include "core/providers.h"
#include "core/session.h"
#include "core/shell.h"

namespace feather {

class AgentCallbacks {
 public:
  virtual ~AgentCallbacks() = default;
  virtual void OnDelta(const std::string& kind, const std::string& text) = 0;
  virtual void OnToolStart(const std::string& name, const std::string& description, const std::string& command) = 0;
  virtual void OnToolEnd(const std::string& name, int exit_code, const std::string& output) = 0;
  virtual void OnStatus(const Meta& meta, double live_elapsed_s) = 0;
  virtual void OnTurnEnd(const std::string& status, const std::string& summary) = 0;
};

class Agent {
 public:
  Agent(Session* session, AgentCallbacks* callbacks);
  ~Agent();

  bool Start();
  bool Send(const std::string& text);
  void Stop();
  void Wait();
  bool Busy() const { return busy_.load(); }
  void ApplyConfig(const Config& config);

  Session& session() { return *session_; }
  const Session& session() const { return *session_; }
  const std::string& last_error() const { return last_error_; }
  std::string LiveStatusLine(double live_elapsed_s) const;

 private:
  void RunTurn(std::string text);
  ModelResponse CallModelWithRetries();
  void Account(const ModelResponse& response);
  void SaveTranscript(bool accepted);
  void AppendNote(const std::string& text);
  void EmitStatus();
  void EmitDelta(const std::string& kind, const std::string& text);
  bool AdoptTranscriptEdit();
  bool RepairToolPairs();
  bool CompactContext(bool force);
  void Interrupted();
  void FinishTurn(const std::string& status, const std::string& summary);
  std::string FriendlyError(const ModelResponse& response) const;
  std::string ToolCallResult(const ToolCall& call, int index, bool* cancelled);
  std::wstring CurrentWorkingDir() const;
  double CurrentElapsedSafe() const;
  void ResetProvider();

  Session* session_ = nullptr;
  AgentCallbacks* callbacks_ = nullptr;
  std::unique_ptr<Provider> provider_;
  std::string prompt_;
  std::string last_error_;
  std::atomic<bool> busy_{false};
  std::atomic<bool> cancelled_{false};
  WinThread thread_;
  ShellRunner shell_;
  std::size_t saved_len_ = 0;
  bool edited_pending_ = false;
  // The transcript as the harness had it before the model's pending edit, so a rejected edit can be undone
  // without dropping what this turn appended.
  std::vector<Json> pre_edit_items_;
  double turn_start_elapsed_ = 0.0;
  double turn_start_monotonic_ = 0.0;
};

}  // namespace feather