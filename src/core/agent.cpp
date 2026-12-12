#include "core/agent.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <sstream>

#include "common/util.h"
#include "core/paths.h"

namespace feather {
namespace {

const char* kNoResult = "[harness] this tool call has no result: the agent process stopped before it returned";

double MonotonicSeconds() {
  using namespace std::chrono;
  return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

std::string GroupDigits(int64_t value) {
  std::string text = std::to_string(value < 0 ? -value : value);
  std::string out;
  int count = 0;
  for (auto it = text.rbegin(); it != text.rend(); ++it) {
    if (count && count % 3 == 0) out.push_back(',');
    out.push_back(*it);
    ++count;
  }
  if (value < 0) out.push_back('-');
  std::reverse(out.begin(), out.end());
  return out;
}

std::vector<Json> TextParts(const std::string& text) {
  Json part = Json::Object();
  part["type"] = "input_text";
  part["text"] = text;
  std::vector<Json> parts;
  parts.push_back(part);
  return parts;
}

std::string ApiHost(const std::string& url) {
  std::size_t scheme = url.find("://");
  std::size_t start = scheme == std::string::npos ? 0 : scheme + 3;
  std::size_t slash = url.find('/', start);
  return slash == std::string::npos ? url.substr(start) : url.substr(start, slash - start);
}

bool IsContextOverflow(const std::string& text) {
  std::string low = ToLowerAscii(text);
  return low.find("context length") != std::string::npos || low.find("context_length") != std::string::npos ||
         low.find("context window") != std::string::npos || low.find("maximum context") != std::string::npos ||
         low.find("prompt is too long") != std::string::npos || low.find("input token count") != std::string::npos ||
         low.find("exceeded the model's context") != std::string::npos ||
         low.find("too many tokens") != std::string::npos ||
         low.find("reduce the length of the messages") != std::string::npos ||
         low.find("model_context_window_exceeded") != std::string::npos;
}

bool IsImageRejected(const std::string& text) {
  std::string low = ToLowerAscii(text);
  return (low.find("image") != std::string::npos || low.find("vision") != std::string::npos ||
          low.find("multimodal") != std::string::npos) &&
         (low.find("invalid") != std::string::npos || low.find("reject") != std::string::npos ||
          low.find("unsupported") != std::string::npos || low.find("decode") != std::string::npos);
}

bool IsReasoningRejected(const std::string& text) {
  std::string low = ToLowerAscii(text);
  return low.find("reasoning") != std::string::npos || low.find("encrypted") != std::string::npos ||
         low.find("thinking") != std::string::npos || low.find("signature") != std::string::npos;
}

bool IsUnpaired(const std::string& text) {
  std::string low = ToLowerAscii(text);
  return low.find("tool") != std::string::npos &&
         (low.find("without") != std::string::npos || low.find("no tool output") != std::string::npos ||
          low.find("function call") != std::string::npos || low.find("function response") != std::string::npos);
}

int64_t EstimateJsonTokens(const Json& value, int depth = 0) {
  if (depth > 64) return 0;
  if (value.is_string()) return static_cast<int64_t>((value.as_string().size() + 3) / 4);
  if (value.is_number() || value.is_bool() || value.is_null()) return 1;
  if (value.is_array()) {
    int64_t total = 2;
    for (const Json& item : value.array_items()) total += EstimateJsonTokens(item, depth + 1) + 1;
    return total;
  }
  if (value.is_object()) {
    std::string type = value["type"].as_string();
    if (type == "input_image" || type == "image" || type == "image_url") return 1500;
    int64_t total = 2;
    for (const auto& item : value.object_items()) {
      total += static_cast<int64_t>((item.first.size() + 3) / 4);
      total += EstimateJsonTokens(item.second, depth + 1) + 2;
    }
    return total;
  }
  return 0;
}

int64_t EstimateItemsTokens(const std::vector<Json>& items) {
  int64_t total = 0;
  for (const Json& item : items) total += EstimateJsonTokens(item) + 4;
  return total;
}

bool IsReplied(const std::string& status) { return status == "replied"; }

}  // namespace

Agent::Agent(Session* session, AgentCallbacks* callbacks) : session_(session), callbacks_(callbacks) {}

Agent::~Agent() {
  Stop();
  Wait();
}

bool Agent::Start() {
  if (!session_) return false;
  if (session_->config.workdir.empty()) session_->config.workdir = WideToUtf8(DefaultWorkspace(session_->id));
  EnsureDirectory(Utf8ToWide(session_->config.workdir));
  ResetProvider();
  saved_len_ = session_->items.size();
  {
    std::string raw;
    if (ReadFile(session_->Path(L"transcript.json"), &raw)) session_->transcript_sha = Sha256Hex(raw);
  }
  if (session_->meta.status == "running" || !provider_->OpenCalls(session_->items).empty()) {
    RepairToolPairs();
  }
  if (session_->meta.status == "running" && provider_->OpenCalls(session_->items).empty()) {
    session_->meta.status = "idle";
  }
  session_->SaveMeta();
  return true;
}

void Agent::ResetProvider() {
  provider_.reset(MakeProvider(session_->config.provider));
  prompt_ = PromptTemplate();
  prompt_ = ReplaceAll(prompt_, "{transcript_path}", WideToUtf8(session_->Path(L"transcript.json")));
  std::string workspace = session_->config.workdir;
  if (workspace.empty()) workspace = WideToUtf8(DefaultWorkspace(session_->id));
  prompt_ = ReplaceAll(prompt_, "{workdir}", workspace);
  prompt_ = ReplaceAll(prompt_, "{image_part}", provider_->ImagePart());
}

void Agent::ApplyConfig(const Config& config) {
  session_->config = config;
  session_->SaveConfig();
  if (!busy_.load()) {
    ResetProvider();
    session_->SaveMeta();
  }
}

bool Agent::Send(const std::string& text) {
  if (busy_.exchange(true)) return false;
  thread_.Join();
  cancelled_.store(false);
  last_error_.clear();
  turn_start_elapsed_ = session_->meta.elapsed_s;
  turn_start_monotonic_ = MonotonicSeconds();
  if (!thread_.Start([this, text]() {
        try {
          RunTurn(text);
        } catch (const std::exception& error) {
          last_error_ = std::string("the turn failed: ") + error.what();
          try {
            FinishTurn("error", last_error_);
          } catch (...) {
            busy_.store(false);
          }
        } catch (...) {
          last_error_ = "the turn failed with an unknown error";
          try {
            FinishTurn("error", last_error_);
          } catch (...) {
            busy_.store(false);
          }
        }
      })) {
    busy_.store(false);
    return false;
  }
  return true;
}

void Agent::Stop() {
  cancelled_.store(true);
  shell_.Cancel();
}

void Agent::Wait() { thread_.Join(); }

void Agent::RunTurn(std::string text) {
  if (!provider_) ResetProvider();
  AdoptTranscriptEdit();
  std::vector<Json> parts = TextParts(text);
  session_->items.push_back(provider_->User(parts));
  if (edited_pending_) pre_edit_items_.push_back(session_->items.back());
  if (session_->title.empty() || session_->title == "New session") {
    session_->title = FirstLine(text, 70);
    if (session_->title.empty()) session_->title = "New session";
  }
  session_->meta.status = "running";
  session_->Journal("user", [&] {
    Json fields = Json::Object();
    fields["text"] = text;
    return fields;
  }());
  session_->SaveTranscript(false);
  saved_len_ = session_->items.size();
  session_->SaveMeta();
  EmitStatus();

  int start_turn = session_->meta.turn;
  int empty_replies = 0;
  bool overflow_compacted = false;
  std::string status = "replied";
  std::string summary;

  while (true) {
    if (cancelled_.load()) {
      Interrupted();
      return;
    }
    if (session_->meta.turn - start_turn >= session_->config.max_turns) {
      FinishTurn("stopped_max_turns", "max_turns=" + std::to_string(session_->config.max_turns) + " reached");
      return;
    }
    if (session_->config.max_cost_usd > 0 && session_->meta.cost_usd >= session_->config.max_cost_usd) {
      FinishTurn("stopped_max_cost", "the configured maximum cost was reached");
      return;
    }

    AdoptTranscriptEdit();
    session_->meta.turn += 1;
    if (!overflow_compacted) CompactContext(false);
    EmitStatus();

    ModelResponse response = CallModelWithRetries();
    if (response.cancelled || cancelled_.load()) {
      Interrupted();
      return;
    }

    if (!response.error.empty()) {
      if (IsContextOverflow(response.error)) {
        if (!overflow_compacted && CompactContext(true)) {
          overflow_compacted = true;
          continue;
        }
        std::string window;
        if (session_->config.context_window > 0) {
          window = " of " + GroupDigits(session_->config.context_window) + " tokens";
        }
        FinishTurn("context_full", "the context no longer fits the model's window" + window +
                                       " (last request: " + GroupDigits(session_->meta.last_context_tokens) +
                                       " tokens before this turn)");
        return;
      }
      if (edited_pending_ && (response.http_status == 400 || response.http_status == 422)) {
        session_->items = pre_edit_items_;
        pre_edit_items_.clear();
        AppendNote("[harness] the API rejected your edited transcript (HTTP " +
                   std::to_string(response.http_status) +
                   "); the transcript was put back the way it was before your edit. Error: " +
                   response.error.substr(0, 1500));
        session_->Journal("transcript_revert", [&] {
          Json f = Json::Object();
          f["error"] = response.error.substr(0, 1500);
          return f;
        }());
        edited_pending_ = false;
        SaveTranscript(false);
        continue;
      }
      if (response.http_status == 400 && IsUnpaired(response.error) && RepairToolPairs()) continue;
      if ((response.http_status == 400 || response.http_status == 422 || response.http_status == 200) &&
          IsImageRejected(response.error)) {
        int removed = provider_->StripImages(session_->items);
        if (removed > 0) {
          AppendNote("[harness] the API rejected an attached image; every image attached so far was removed from "
                     "your transcript.");
          session_->Journal("image_strip", Json::Object());
          SaveTranscript(false);
          continue;
        }
      }
      if (response.http_status == 400 && IsReasoningRejected(response.error)) {
        int removed = provider_->StripReasoning(session_->items);
        if (removed > 0) {
          AppendNote("[harness] the API rejected earlier reasoning items, so they were removed from your transcript.");
          session_->Journal("reasoning_strip", Json::Object());
          SaveTranscript(false);
          continue;
        }
      }
      std::string friendly = FriendlyError(response);
      last_error_ = friendly;
      FinishTurn("error", friendly);
      return;
    }

    edited_pending_ = false;
    pre_edit_items_.clear();
    Account(response);
    if (response.refused) {
      SaveTranscript(true);
      FinishTurn("stopped_refusal",
                 response.refusal_detail.empty() ? "the model's safety classifier declined this turn" :
                                                   response.refusal_detail);
      return;
    }

    if (response.calls.empty() && response.reply_text.empty() && response.status != "incomplete") {
      ++empty_replies;
      if (empty_replies >= 3) {
        FinishTurn("error", "the model returned no assistant text or tool calls in 3 consecutive responses; "
                            "no final answer was received");
        return;
      }
      EmitDelta("reset", "");
      Sleep(500);
      continue;
    }
    empty_replies = 0;

    for (const Json& item : response.output_items) session_->items.push_back(item);
    if (response.status == "incomplete") {
      AppendNote("[harness] the model response was cut off: " + response.incomplete_details.dump(-1));
    }
    if (!response.reply_text.empty()) {
      session_->Journal("assistant", [&] {
        Json f = Json::Object();
        f["text"] = response.reply_text;
        return f;
      }());
    }

    int call_index = 0;
    for (const ToolCall& call : response.calls) {
      if (cancelled_.load()) {
        Interrupted();
        return;
      }
      ++call_index;
      bool tool_cancelled = false;
      std::string result = ToolCallResult(call, call_index, &tool_cancelled);
      session_->items.push_back(provider_->ToolResult(call.call_id, result));
      session_->meta.tool_calls += 1;
      if (tool_cancelled || cancelled_.load()) {
        Interrupted();
        return;
      }
    }

    AdoptTranscriptEdit();
    if (session_->config.status_line) {
      AppendNote(LiveStatusLine(CurrentElapsedSafe()));
    }
    SaveTranscript(true);
    session_->SaveMeta();
    EmitStatus();

    if (response.calls.empty() && response.status != "incomplete") {
      status = "replied";
      summary = response.reply_text;
      break;
    }
  }

  FinishTurn(status, summary);
}

double Agent::CurrentElapsedSafe() const {
  if (busy_.load()) return session_->meta.elapsed_s + (MonotonicSeconds() - turn_start_monotonic_);
  return session_->meta.elapsed_s;
}

void Agent::EmitStatus() {
  if (callbacks_) callbacks_->OnStatus(session_->meta, CurrentElapsedSafe());
}

void Agent::EmitDelta(const std::string& kind, const std::string& text) {
  if (callbacks_) callbacks_->OnDelta(kind, text);
}

void Agent::AppendNote(const std::string& text) {
  if (!provider_) return;
  session_->items.push_back(provider_->Note(text));
  session_->Journal("harness_note", [&] {
    Json f = Json::Object();
    f["text"] = text;
    return f;
  }());
}

void Agent::SaveTranscript(bool accepted) {
  bool good = accepted && !edited_pending_;
  session_->SaveTranscript(good);
  saved_len_ = session_->items.size();
}

bool Agent::AdoptTranscriptEdit() {
  std::string raw;
  if (!ReadFile(session_->Path(L"transcript.json"), &raw)) return false;
  std::string digest = Sha256Hex(raw);
  if (digest == session_->transcript_sha) return false;
  Json root = Json::Parse(raw, nullptr);
  const Json& list = root.is_object() ? root["items"] : root;
  if (!list.is_array()) {
    session_->transcript_sha = digest;
    AppendNote("[harness] transcript.json was edited but could not be loaded; the previous transcript is used.");
    return false;
  }
  std::vector<Json> edited;
  for (const Json& item : list.array_items()) {
    if (!item.is_object()) {
      session_->transcript_sha = digest;
      AppendNote("[harness] transcript.json was edited but contains a non-object item; the previous transcript is used.");
      return false;
    }
    edited.push_back(item);
  }
  std::size_t before = session_->items.size();
  std::size_t saved = std::min(saved_len_, session_->items.size());
  std::vector<Json> tail(session_->items.begin() + static_cast<std::ptrdiff_t>(saved), session_->items.end());
  if (edited_pending_) {
    pre_edit_items_.insert(pre_edit_items_.end(), tail.begin(), tail.end());
  } else {
    pre_edit_items_ = session_->items;
  }
  session_->items = edited;
  session_->items.insert(session_->items.end(), tail.begin(), tail.end());
  session_->transcript_sha = digest;
  session_->meta.transcript_edits += 1;
  edited_pending_ = true;
  std::ostringstream note;
  note << "[harness] loaded your edited transcript.json (" << saved << " -> " << edited.size() << " items";
  if (!tail.empty()) note << "; the " << tail.size() << " items of the current turn were appended after them";
  note << ").";
  AppendNote(note.str());
  session_->Journal("transcript_edit", [&] {
    Json f = Json::Object();
    f["items_before"] = static_cast<int64_t>(before);
    f["items_after"] = static_cast<int64_t>(session_->items.size());
    f["tail"] = static_cast<int64_t>(tail.size());
    f["tokens_before"] = session_->meta.last_context_tokens;
    return f;
  }());
  EmitStatus();
  return true;
}

bool Agent::RepairToolPairs() {
  if (!provider_) return false;
  int added = provider_->PairCalls(session_->items, kNoResult);
  if (added <= 0) return false;
  AppendNote("[harness] " + std::to_string(added) +
             " tool call(s) had no result because the agent process stopped before they returned; each got an error "
             "result. Re-run them if still needed.");
  session_->Journal("tool_result_repair", [&] {
    Json f = Json::Object();
    f["added"] = added;
    return f;
  }());
  SaveTranscript(false);
  return true;
}

ModelResponse Agent::CallModelWithRetries() {
  Config& cfg = session_->config;
  std::string key = ResolveApiKey(cfg);
  session_->meta.auth = key.empty() ? "none" : "api_key";
  int limit = std::max(0, std::max(cfg.request_max_retries, cfg.stream_max_retries));
  bool local_address = ApiHost(cfg.api_base).find("127.0.0.1") != std::string::npos ||
                       ApiHost(cfg.api_base).find("localhost") != std::string::npos;
  ModelResponse last;
  int retries = 0;
  int network_retries = 0;
  while (true) {
    if (cancelled_.load()) {
      last.cancelled = true;
      return last;
    }
    if (retries > 0 || network_retries > 0) EmitDelta("reset", "");
    DeltaSink sink = [&](const std::string& kind, const std::string& text) { EmitDelta(kind, text); };
    ModelResponse response = provider_->Send(cfg, session_->items, prompt_, key, session_->meta.session_id, sink,
                                             &cancelled_);
    if (response.cancelled) return response;
    if (response.error.empty() && response.http_status == 200) return response;
    last = response;
    if (!response.retryable) return last;
    bool network = response.http_status == 0;
    if (local_address && network && retries >= 2) return last;
    if (retries >= limit && !(network && cfg.unbounded_connection_retries)) return last;
    if (network && retries >= limit && network_retries >= 60) return last;
    double wait = response.retry_after >= 0 ? response.retry_after : std::min(8.0, 0.5 * std::pow(2.0, retries));
    if (network && retries >= limit) {
      wait = std::min(60.0, 5.0 * std::pow(2.0, std::min(network_retries, 4)));
      ++network_retries;
    } else {
      ++retries;
    }
    if (network && local_address) wait = 1.0;
    session_->Journal("retry", [&] {
      Json f = Json::Object();
      f["attempt"] = retries + network_retries + 1;
      f["status"] = response.http_status;
      f["wait_s"] = wait;
      f["error"] = response.error.substr(0, 2000);
      return f;
    }());
    double end = MonotonicSeconds() + wait;
    while (MonotonicSeconds() < end) {
      if (cancelled_.load()) {
        last.cancelled = true;
        return last;
      }
      Sleep(100);
    }
  }
}

void Agent::Account(const ModelResponse& response) {
  Meta& meta = session_->meta;
  Usage usage = response.usage;
  CostResult cost = ComputeCost(session_->config.model, usage);
  meta.model_calls += 1;
  meta.input_tokens += usage.input_tokens;
  meta.cached_tokens += usage.cached_tokens;
  meta.cache_write_tokens += usage.cache_write_tokens;
  meta.output_tokens += usage.output_tokens;
  meta.reasoning_tokens += usage.reasoning_tokens;
  meta.cost_usd += cost.usd;
  if (!cost.known) meta.cost_known = false;
  if (usage.input_tokens > 0) meta.last_context_tokens = usage.input_tokens;
  session_->Journal("model_call", [&] {
    Json f = Json::Object();
    f["model"] = response.model.empty() ? session_->config.model : response.model;
    f["status"] = response.status;
    f["input_tokens"] = usage.input_tokens;
    f["cached_tokens"] = usage.cached_tokens;
    f["cache_write_tokens"] = usage.cache_write_tokens;
    f["output_tokens"] = usage.output_tokens;
    f["reasoning_tokens"] = usage.reasoning_tokens;
    f["cost_usd"] = cost.known ? cost.usd : Json();
    return f;
  }());
}

std::string Agent::ToolCallResult(const ToolCall& call, int index, bool* cancelled) {
  if (!call.invalid.empty()) return call.name + ": " + call.invalid;
  std::string error;
  Json args = Json::Parse(call.arguments.empty() ? "{}" : call.arguments, &error);
  if (!args.is_object()) {
    return call.name + ": arguments must be a JSON object; nothing was run. Received: " +
           call.arguments.substr(0, 500);
  }
  if (call.name != "cmd") return "unknown tool " + call.name;
  session_->meta.cmd_calls += 1;
  if (!args["command"].is_string()) {
    return "cmd: missing or invalid argument 'command'; nothing was run. Received: " +
           args.dump(-1).substr(0, 500);
  }
  std::string command = args["command"].as_string();
  std::string description = args["description"].as_string();
  if (description.empty()) description = FirstLine(command, 90);
  int timeout = session_->config.cmd_timeout_s;
  if (args.has("timeout_s") && !args["timeout_s"].is_null()) {
    if (args["timeout_s"].is_number()) {
      timeout = static_cast<int>(args["timeout_s"].as_int64(timeout));
    } else if (args["timeout_s"].is_string()) {
      std::string raw = args["timeout_s"].as_string();
      char* end = nullptr;
      long value = std::strtol(raw.c_str(), &end, 10);
      if (!end || *end != '\0' || value < 1 || value > 86400) {
        return "cmd: timeout_s must be a number of seconds; nothing was run";
      }
      timeout = static_cast<int>(value);
    } else {
      return "cmd: timeout_s must be a number of seconds; nothing was run";
    }
  }
  if (timeout < 1 || timeout > 86400) return "cmd: timeout_s must be between 1 and 86400 seconds";

  std::wstring workdir = CurrentWorkingDir();
  std::wstring output_path = session_->OutputPath(session_->meta.turn, index);
  if (callbacks_) callbacks_->OnToolStart("cmd", description, command);
  session_->Journal("tool_call", [&] {
    Json f = Json::Object();
    f["tool"] = "cmd";
    f["args"] = args;
    return f;
  }());

  ShellResult result = shell_.Run(command, workdir, timeout, &cancelled_, output_path);
  if (result.cancelled || cancelled_.load()) {
    if (cancelled) *cancelled = true;
    if (callbacks_) callbacks_->OnToolEnd("cmd", -1, "[interrupted]");
    session_->Journal("tool_result", [&] {
      Json f = Json::Object();
      f["tool"] = "cmd";
      f["exit_code"] = -1;
      f["cancelled"] = true;
      return f;
    }());
    return "[interrupted by the user before this finished]";
  }

  std::string final_text;
  if (!result.launched) {
    final_text = "cmd: " + result.error;
    if (callbacks_) callbacks_->OnToolEnd("cmd", -1, final_text);
  } else {
    std::string shown = TruncateMiddle(result.output, static_cast<std::size_t>(session_->config.tool_output_max_chars),
                                       WideToUtf8(output_path));
    if (!shown.empty() && shown.back() != '\n') shown += '\n';
    std::ostringstream tail;
    if (result.killed) {
      tail << "[killed after " << timeout << "s timeout]";
    } else {
      char buffer[64];
      std::snprintf(buffer, sizeof(buffer), "[exit %d, %.1fs]", result.exit_code, result.duration_s);
      tail << buffer;
    }
    final_text = shown + tail.str();
    std::string preview = final_text;
    if (preview.size() > 6000) preview = preview.substr(0, 6000) + "\n…";
    if (callbacks_) callbacks_->OnToolEnd("cmd", result.exit_code, preview);
    session_->Journal("tool_result", [&] {
      Json f = Json::Object();
      f["tool"] = "cmd";
      f["exit_code"] = result.exit_code;
      f["killed"] = result.killed;
      f["duration_s"] = result.duration_s;
      f["chars"] = static_cast<int64_t>(result.output.size());
      f["output"] = WideToUtf8(output_path);
      return f;
    }());
  }
  return final_text;
}

std::wstring Agent::CurrentWorkingDir() const {
  std::wstring workdir = Utf8ToWide(session_->config.workdir);
  if (workdir.empty()) workdir = DefaultWorkspace(session_->id);
  EnsureDirectory(workdir);
  return workdir;
}

std::string Agent::FriendlyError(const ModelResponse& response) const {
  std::string host = ApiHost(session_->config.api_base);
  std::string detail = response.error;
  if (response.http_status == 0) {
    return "No answer from " + (host.empty() ? std::string("the service") : host) + ": " + detail;
  }
  if (response.http_status == 401) {
    return host + " did not accept the API key (HTTP 401): " + detail +
           " Check the key in Settings, or the variable named by api_key_env.";
  }
  if (response.http_status == 402) return host + " says the account has no credit or quota left: " + detail;
  if (response.http_status == 403) return host + " refused the request (HTTP 403): " + detail;
  if (response.http_status == 404) {
    return host + " does not know the model " + session_->config.model + " or the address (HTTP 404): " + detail;
  }
  if (response.http_status == 413) return "The request is too large for " + host + " (HTTP 413): " + detail;
  if (response.http_status == 429) return host + " is limiting requests from this account (HTTP 429): " + detail;
  if (response.http_status >= 500) return host + " is failing (HTTP " + std::to_string(response.http_status) + "): " + detail;
  if (response.http_status == 200) return host + " sent a reply that could not be read: " + detail;
  return host + " answered HTTP " + std::to_string(response.http_status) + ": " + detail;
}

bool Agent::CompactContext(bool force) {
  if (!provider_) return false;
  const Config& cfg = session_->config;
  if (!force && !cfg.compaction_enabled) return false;
  int64_t threshold = cfg.compaction_threshold;
  if (threshold <= 0 && cfg.context_window > 0) threshold = cfg.context_window * 9 / 10;
  if (threshold <= 0) threshold = 100000;
  int64_t tokens_before = std::max<int64_t>(session_->meta.last_context_tokens, EstimateItemsTokens(session_->items));
  if (!force && tokens_before <= threshold) return false;
  if (session_->items.size() < 8) return false;

  int64_t keep_tokens = std::max<int64_t>(2000, cfg.keep_recent_tokens);
  std::size_t keep_count = 0;
  int64_t accumulated = 0;
  for (std::size_t i = session_->items.size(); i-- > 0;) {
    accumulated += EstimateJsonTokens(session_->items[i]) + 4;
    ++keep_count;
    if (accumulated >= keep_tokens && keep_count >= 4) break;
  }
  std::size_t split = session_->items.size() > keep_count ? session_->items.size() - keep_count : 0;
  if (split < 2) return false;
  std::vector<Json> kept(session_->items.begin() + static_cast<std::ptrdiff_t>(split), session_->items.end());
  std::string history;
  for (std::size_t i = 0; i < split; ++i) {
    std::string dumped = session_->items[i].dump(-1);
    if (dumped.size() > 30000) dumped = dumped.substr(0, 30000) + "\n…[truncated]…";
    history += dumped;
    history.push_back('\n');
    if (history.size() > 400000) {
      history += "\n…[earlier history truncated for the summary]…\n";
      break;
    }
  }
  std::string summary_prompt =
      "Summarize the conversation below for a coding agent that will continue the task. Preserve the person's "
      "requirements, decisions, file paths, commands and their results, unresolved errors, and the current state. "
      "Reply with the summary only, without tool calls.\n\n" + history;
  std::vector<Json> summary_items = TextParts(summary_prompt);
  Json user = provider_->User(summary_items);
  std::vector<Json> request_items;
  request_items.push_back(user);
  Config summary_config = cfg;
  summary_config.stream = false;
  summary_config.max_output_tokens = 8192;
  std::string key = ResolveApiKey(cfg);
  DeltaSink none = [](const std::string&, const std::string&) {};
  ModelResponse summary = provider_->Send(summary_config, request_items, "You summarize conversations.",
                                          key, session_->meta.session_id, none, &cancelled_);
  if (summary.cancelled || !summary.error.empty() || summary.reply_text.empty() || !summary.calls.empty()) {
    session_->Journal("compaction_failed", [&] {
      Json f = Json::Object();
      f["error"] = summary.error.empty() ? "the summary was empty" : summary.error.substr(0, 1000);
      return f;
    }());
    return false;
  }
  Account(summary);
  std::string replacement_text = "[harness] context summary (earlier messages were compacted)\n\n" + summary.reply_text;
  std::vector<Json> replacement;
  replacement.push_back(provider_->User(TextParts(replacement_text)));
  for (const Json& item : kept) replacement.push_back(item);
  std::wstring archive = PathJoin(session_->LogDir(), L"compaction-" + Utf8ToWide(std::to_string(session_->meta.turn)) +
                                                          L"-" + Utf8ToWide(RandomHex(4)) + L".json");
  Json archive_root = Json::Object();
  Json archive_items = Json::Array();
  for (const Json& item : session_->items) archive_items.push_back(item);
  archive_root["items"] = archive_items;
  WriteFileAtomic(archive, archive_root.dump(1) + "\n");
  session_->items = replacement;
  session_->meta.last_context_tokens = 0;
  session_->meta.transcript_edits += 1;
  SaveTranscript(false);
  session_->Journal("compaction", [&] {
    Json f = Json::Object();
    f["tokens_before"] = tokens_before;
    f["old_items"] = static_cast<int64_t>(split);
    f["new_items"] = static_cast<int64_t>(replacement.size());
    f["archive"] = WideToUtf8(archive);
    return f;
  }());
  EmitStatus();
  return true;
}

void Agent::Interrupted() {
  if (provider_) {
    std::vector<ToolCall> open = provider_->OpenCalls(session_->items);
    for (const ToolCall& call : open) {
      session_->items.push_back(provider_->ToolResult(call.call_id, "[interrupted by the user before this finished]"));
    }
  }
  AppendNote("[harness] the user interrupted your previous turn.");
  session_->meta.status = "interrupted";
  session_->SaveTranscript(false);
  session_->SaveMeta();
  session_->Journal("interrupt", Json::Object());
  FinishTurn("interrupted", "the turn was stopped");
}

void Agent::FinishTurn(const std::string& status, const std::string& summary) {
  session_->meta.elapsed_s = turn_start_elapsed_ + (MonotonicSeconds() - turn_start_monotonic_);
  session_->meta.status = IsReplied(status) ? "idle" : status;
  session_->meta.finish_summary = IsReplied(status) ? "" : summary;
  session_->Finish(status, summary);
  session_->meta.status = IsReplied(status) ? "idle" : status;
  if (IsReplied(status)) session_->meta.finish_summary.clear();
  session_->SaveMeta();
  session_->Log("finished: " + status + " after " + std::to_string(session_->meta.turn) + " turns, " +
                FormatMoney(session_->meta.cost_usd, session_->meta.cost_known));
  EmitStatus();
  if (callbacks_) callbacks_->OnTurnEnd(status, summary);
  busy_.store(false);
}

std::string Agent::LiveStatusLine(double live_elapsed_s) const {
  std::ostringstream ss;
  ss << "[harness] turn " << session_->meta.turn << " | context " << GroupDigits(session_->meta.last_context_tokens);
  if (session_->config.context_window > 0) ss << " / " << GroupDigits(session_->config.context_window);
  ss << " tokens | total in " << GroupDigits(session_->meta.input_tokens) << " (cached "
     << GroupDigits(session_->meta.cached_tokens) << ") out " << GroupDigits(session_->meta.output_tokens);
  if (session_->meta.cost_known) ss << " | " << FormatMoney(session_->meta.cost_usd, true);
  ss << " | " << FormatDuration(live_elapsed_s) << " elapsed";
  return ss.str();
}

}  // namespace feather