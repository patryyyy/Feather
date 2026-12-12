#include "core/session.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <sstream>

#include "common/util.h"
#include "core/paths.h"

namespace feather {
namespace {

const char* kPromptTemplate =
    "You are a coding agent. You run inside a minimal framework: one loop that sends this conversation to you, "
    "executes the tools you call, and appends their results. Nothing else is decided for you. How you approach the "
    "task, how you use your context, and so on are all yours to manage. We do not restrict how you complete the "
    "task; your goal is to complete it as efficiently and accurately as possible, giving it your best effort.\n\n"
    "Tool: cmd. On this Windows XP machine it runs a command line with cmd.exe /d /s /c: use Windows cmd syntax "
    "(dir, type, echo with > and >>, copy, findstr). POSIX shell syntax is not available: there is no cat, ls, pwd, "
    "grep or heredoc. Call the tool to run a command; a command written in a reply as text or inside a code block is "
    "not executed.\n\n"
    "Your default read and write folder is the current workspace: {workdir}. Relative paths are resolved there, and "
    "that is where your work belongs unless the person says otherwise.\n\n"
    "Your editable context is stored in {transcript_path}. The framework writes it after every turn. You can edit "
    "it to remove, shorten or reorganize anything; if the file changes, your version is what gets sent next. Good "
    "context management should reduce overhead and remove irrelevant information from the context so you can stay "
    "more focused and do better work. To view an image, add it as {image_part} to {transcript_path}; you will see it "
    "on the next turn.\n\n"
    "After each turn the framework appends one line with the turn number, the current context size, tokens and cost "
    "so far, and elapsed time. When the task is done, reply without calling a tool: that reply ends the task, so say "
    "what was produced and where.\n";

std::string MetaString(const Json& value, const std::string& fallback = "") {
  return value.is_string() ? value.as_string() : fallback;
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

bool RemoveTree(const std::wstring& path) {
  DWORD attrs = GetFileAttributesW(path.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES) return true;
  if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(path.c_str()) != FALSE;
  WIN32_FIND_DATAW data;
  HANDLE find = FindFirstFileW(PathJoin(path, L"*").c_str(), &data);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
      RemoveTree(PathJoin(path, data.cFileName));
    } while (FindNextFileW(find, &data));
    FindClose(find);
  }
  return RemoveDirectoryW(path.c_str()) != FALSE;
}

Json MetaToJson(const Meta& meta) {
  Json out = Json::Object();
  out["turn"] = meta.turn;
  out["model_calls"] = meta.model_calls;
  out["cmd_calls"] = meta.cmd_calls;
  out["tool_calls"] = meta.tool_calls;
  out["transcript_edits"] = meta.transcript_edits;
  out["input_tokens"] = meta.input_tokens;
  out["cached_tokens"] = meta.cached_tokens;
  out["cache_write_tokens"] = meta.cache_write_tokens;
  out["output_tokens"] = meta.output_tokens;
  out["reasoning_tokens"] = meta.reasoning_tokens;
  out["cost_usd"] = meta.cost_usd;
  out["cost_known"] = meta.cost_known;
  out["last_context_tokens"] = meta.last_context_tokens;
  out["elapsed_s"] = meta.elapsed_s;
  out["status"] = meta.status;
  out["auth"] = meta.auth;
  out["session_id"] = meta.session_id;
  out["transcript_sha"] = meta.transcript_sha;
  if (!meta.finish_summary.empty()) out["finish_summary"] = meta.finish_summary;
  out["created"] = meta.created;
  out["updated"] = meta.updated;
  return out;
}

Meta MetaFromJson(const Json& value) {
  Meta meta;
  if (!value.is_object()) return meta;
  meta.turn = static_cast<int>(value["turn"].as_int64(meta.turn));
  meta.model_calls = static_cast<int>(value["model_calls"].as_int64(meta.model_calls));
  const Json& cmd_calls = value.has("cmd_calls") ? value["cmd_calls"] : value["bash_calls"];
  meta.cmd_calls = static_cast<int>(cmd_calls.as_int64(meta.cmd_calls));
  meta.tool_calls = static_cast<int>(value["tool_calls"].as_int64(meta.tool_calls));
  meta.transcript_edits = static_cast<int>(value["transcript_edits"].as_int64(meta.transcript_edits));
  meta.input_tokens = value["input_tokens"].as_int64(0);
  meta.cached_tokens = value["cached_tokens"].as_int64(0);
  meta.cache_write_tokens = value["cache_write_tokens"].as_int64(0);
  meta.output_tokens = value["output_tokens"].as_int64(0);
  meta.reasoning_tokens = value["reasoning_tokens"].as_int64(0);
  meta.cost_usd = value["cost_usd"].as_double(0);
  meta.cost_known = value["cost_known"].as_bool(true);
  meta.last_context_tokens = value["last_context_tokens"].as_int64(0);
  meta.elapsed_s = value["elapsed_s"].as_double(0);
  meta.status = MetaString(value["status"], "idle");
  meta.auth = MetaString(value["auth"], "none");
  meta.session_id = MetaString(value["session_id"]);
  meta.transcript_sha = MetaString(value["transcript_sha"]);
  meta.finish_summary = MetaString(value["finish_summary"]);
  meta.created = value["created"].as_int64(0);
  meta.updated = value["updated"].as_int64(0);
  return meta;
}

}  // namespace

std::string PromptTemplate() { return kPromptTemplate; }

bool Session::Create(const Config& base_config, const std::string& working_dir_utf8) {
  id = NewId();
  dir = SessionDir(id);
  if (!EnsureDirectory(dir)) return false;
  EnsureDirectory(LogDir());
  EnsureDirectory(PathJoin(LogDir(), L"outputs"));
  EnsureDirectory(StateDir());

  title = "New session";

  config = base_config;
  if (!working_dir_utf8.empty()) config.workdir = working_dir_utf8;
  if (config.workdir.empty()) config.workdir = WideToUtf8(DefaultWorkspace(id));
  if (!EnsureDirectory(Utf8ToWide(config.workdir))) return false;

  meta = Meta();
  meta.session_id = RandomHex(16);
  meta.created = NowUnix();
  meta.updated = meta.created;
  meta.status = "idle";
  items.clear();

  WriteFileAtomic(Path(L"prompt.md"), PromptTemplate());
  if (!SaveConfig()) return false;
  if (!SaveTranscript(false)) return false;
  return SaveMeta();
}

bool Session::Load(const std::string& session_id) {
  id = session_id;
  dir = SessionDir(id);
  if (!IsDirectory(dir)) return false;
  config = Config::Load(Path(L"config.json"));
  if (config.workdir.empty()) config.workdir = WideToUtf8(DefaultWorkspace(id));
  std::string meta_raw;
  if (ReadFile(Path(L".state\\meta.json"), &meta_raw)) {
    meta = MetaFromJson(Json::Parse(meta_raw, nullptr));
  }
  if (meta.session_id.empty()) meta.session_id = RandomHex(16);
  if (meta.created == 0) meta.created = NowUnix();
  if (meta.updated == 0) meta.updated = meta.created;
  std::string info_raw;
  if (ReadFile(Path(L"session.json"), &info_raw)) {
    Json value = Json::Parse(info_raw, nullptr);
    title = value["title"].as_string();
  }
  LoadTranscriptFromDisk();
  if (title.empty()) title = ProbeTitle(items);
  if (title.empty()) title = "New session";
  return true;
}

bool Session::ReloadConfig() {
  Config loaded = Config::Load(Path(L"config.json"));
  if (loaded.workdir.empty()) return false;
  config = loaded;
  return true;
}

bool Session::SaveConfig() const { return config.Save(Path(L"config.json")); }

bool Session::LoadTranscriptFromDisk() {
  std::string raw;
  if (!ReadFile(Path(L"transcript.json"), &raw)) {
    items.clear();
    transcript_sha.clear();
    return false;
  }
  std::string error;
  Json root = Json::Parse(raw, &error);
  const Json& list = root.is_object() ? root["items"] : root;
  if (!list.is_array()) {
    std::string good;
    if (ReadFile(Path(L".state\\transcript.last_good.json"), &good)) {
      Json fallback = Json::Parse(good, nullptr);
      const Json& fallback_list = fallback.is_object() ? fallback["items"] : fallback;
      if (fallback_list.is_array()) {
        items.clear();
        for (const Json& item : fallback_list.array_items()) items.push_back(item);
        transcript_sha = Sha256Hex(good);
        return true;
      }
    }
    items.clear();
    transcript_sha.clear();
    return false;
  }
  items.clear();
  for (const Json& item : list.array_items()) items.push_back(item);
  transcript_sha = Sha256Hex(raw);
  return true;
}

bool Session::SaveTranscript(bool accepted_by_api) {
  Json root = Json::Object();
  Json list = Json::Array();
  for (const Json& item : items) list.push_back(item);
  root["items"] = list;
  std::string raw = root.dump(1) + "\n";
  if (!WriteFileAtomic(Path(L"transcript.json"), raw)) return false;
  transcript_sha = Sha256Hex(raw);
  meta.transcript_sha = transcript_sha;
  meta.updated = NowUnix();
  if (accepted_by_api) {
    WriteFileAtomic(Path(L".state\\transcript.last_good.json"), raw);
  }
  return true;
}

bool Session::SaveMeta() {
  meta.updated = NowUnix();
  if (!EnsureDirectory(StateDir())) return false;
  if (!WriteFileAtomic(Path(L".state\\meta.json"), MetaToJson(meta).dump(1) + "\n")) return false;
  return SaveInfo();
}

bool Session::SaveInfo() {
  Json info = Json::Object();
  info["id"] = id;
  info["title"] = title.empty() ? ProbeTitle(items) : title;
  info["cwd"] = config.workdir;
  info["model"] = config.model;
  info["provider"] = config.provider;
  if (!config.workspace_id.empty()) info["workspace_id"] = config.workspace_id;
  info["created"] = meta.created;
  info["updated"] = meta.updated;
  info["status"] = meta.status;
  info["cost_usd"] = meta.cost_usd;
  info["cost_known"] = meta.cost_known;
  info["input_tokens"] = meta.input_tokens;
  info["output_tokens"] = meta.output_tokens;
  return WriteFileAtomic(Path(L"session.json"), info.dump(1) + "\n");
}

std::wstring Session::Path(const std::wstring& relative) const { return PathJoin(dir, relative); }
std::wstring Session::LogDir() const { return PathJoin(dir, L"log"); }
std::wstring Session::StateDir() const { return PathJoin(dir, L".state"); }

std::wstring Session::OutputPath(int turn, int call) const {
  wchar_t name[64];
  std::swprintf(name, 64, L"t%03d_c%d.txt", turn, call);
  return PathJoin(LogDir(), PathJoin(L"outputs", name));
}

void Session::Journal(const std::string& event, const Json& fields) {
  Json entry = fields.is_object() ? fields : Json::Object();
  entry["ts"] = NowUnix();
  entry["event"] = event;
  EnsureDirectory(LogDir());
  std::wstring path = Path(L"log\\journal.jsonl");
  AppendFile(path, entry.dump(-1) + "\n");
}

void Session::Log(const std::string& line) {
  EnsureDirectory(LogDir());
  std::wstring path = Path(L"log\\harness.log");
  AppendFile(path, "[" + FormatLocalTime(NowUnix()) + "] " + line + "\n");
}

void Session::Finish(const std::string& status, const std::string& summary) {
  meta.status = status;
  meta.finish_summary = summary;
  WriteFileAtomic(Path(L"log\\result.md"), "# " + status + "\n\n" + summary + "\n");
  Journal("finish", [&] {
    Json f = Json::Object();
    f["status"] = status;
    f["summary"] = summary.substr(0, 2000);
    return f;
  }());
  SaveTranscript(false);
  SaveMeta();
}

std::string Session::StatusLine() const {
  std::ostringstream ss;
  ss << "[harness] turn " << meta.turn << " | context " << GroupDigits(meta.last_context_tokens);
  if (config.context_window > 0) ss << " / " << GroupDigits(config.context_window);
  ss << " tokens | total in " << GroupDigits(meta.input_tokens) << " (cached " << GroupDigits(meta.cached_tokens)
     << ") out " << GroupDigits(meta.output_tokens);
  if (meta.cost_known) ss << " | " << FormatMoney(meta.cost_usd, true);
  ss << " | " << FormatDuration(meta.elapsed_s) << " elapsed";
  return ss.str();
}

SessionInfo Session::Info() const {
  SessionInfo info;
  info.id = id;
  info.cwd = config.workdir;
  info.model = config.model;
  info.provider = config.provider;
  info.workspace_id = config.workspace_id;
  info.status = meta.status;
  info.created = meta.created;
  info.updated = meta.updated;
  info.cost_usd = meta.cost_usd;
  info.input_tokens = meta.input_tokens;
  info.output_tokens = meta.output_tokens;
  info.valid = true;
  std::string info_raw;
  if (ReadFile(Path(L"session.json"), &info_raw)) {
    Json value = Json::Parse(info_raw, nullptr);
    info.title = value["title"].as_string();
  }
  if (info.title.empty()) info.title = title;
  if (info.title.empty()) info.title = ProbeTitle(items);
  if (info.title.empty()) info.title = "New session";
  return info;
}

std::vector<SessionInfo> Session::List() {
  std::vector<SessionInfo> sessions;
  for (const std::wstring& name : ListDirectories(SessionsDir())) {
    Session session;
    if (!session.Load(WideToUtf8(name))) continue;
    sessions.push_back(session.Info());
  }
  std::sort(sessions.begin(), sessions.end(), [](const SessionInfo& a, const SessionInfo& b) {
    if (a.updated != b.updated) return a.updated > b.updated;
    return a.id > b.id;
  });
  return sessions;
}

bool Session::Delete(const std::string& session_id) { return RemoveTree(SessionDir(session_id)); }

std::string Session::ProbeTitle(const std::vector<Json>& items) {
  for (const Json& item : items) {
    std::string role = item["role"].as_string();
    if (role == "assistant" || role == "tool" || role == "developer" || role == "system") continue;
    const Json& content = item["content"];
    std::string text;
    if (content.is_string()) {
      text = content.as_string();
    } else if (content.is_array()) {
      for (const Json& part : content.array_items()) {
        if (part["type"].as_string() == "input_text" || part["type"].as_string() == "text") {
          text += part["text"].as_string();
        } else if (part["type"].as_string() == "tool_result") {
          text.clear();
          break;
        }
      }
    }
    text = FirstLine(text, 80);
    if (!text.empty()) return text;
  }
  return "New session";
}

}  // namespace feather