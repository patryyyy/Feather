#include "ui/mainwindow.h"

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <uxtheme.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "common/json.h"
#include "common/util.h"
#include "core/paths.h"
#include "ui/resource.h"
#include "ui/settings.h"
#include "ui/theme.h"

namespace feather {
namespace {

const wchar_t* kMainClass = L"FeatherMainWindow";
constexpr UINT kDeltaMessage = WM_APP + 1;
constexpr UINT kStatusMessage = WM_APP + 2;
constexpr UINT kTurnEndMessage = WM_APP + 3;
constexpr UINT kToolStartMessage = WM_APP + 4;
constexpr UINT kToolEndMessage = WM_APP + 5;
constexpr int kSessionTreeId = 1002;
constexpr int kModelComboId = 2101;
constexpr int kEffortComboId = 2102;
const wchar_t* kOtherWorkspace = L"__other__";

struct StatusPayload {
  Meta meta;
  double live_elapsed = 0;
};

struct TurnEndPayload {
  std::string status;
  std::string summary;
};

struct ToolStartPayload {
  std::string name;
  std::string description;
  std::string command;
};

struct ToolEndPayload {
  std::string name;
  int exit_code = -1;
  std::string output;
};

std::wstring Comma(int64_t value) {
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
  return Utf8ToWide(out);
}

std::wstring TrimWide(const std::wstring& text) {
  std::string utf8 = WideToUtf8(text);
  return Utf8ToWide(Trim(utf8));
}

std::string TextOf(const Json& content) {
  if (content.is_string()) return content.as_string();
  if (!content.is_array()) return std::string();
  std::string text;
  for (const Json& part : content.array_items()) {
    std::string type = part["type"].as_string();
    if (type == "text" || type == "output_text" || type == "input_text") text += part["text"].as_string();
  }
  return text;
}

bool IsStatusLine(const std::string& text) {
  return StartsWith(text, "[harness] turn ") && text.find(" tokens ") != std::string::npos;
}

std::wstring ProviderLabel(const std::string& provider) {
  if (provider == "openai-chat") return L"Chat Completions";
  if (provider == "anthropic") return L"Anthropic Messages";
  return L"OpenAI Responses";
}

std::string ArgString(const Json& args, const char* key) {
  return args[key].is_string() ? args[key].as_string() : std::string();
}

struct ToolInfo {
  std::string description;
  std::string command;
};

ToolInfo ParseToolArgs(const std::string& arguments) {
  ToolInfo info;
  Json args = Json::Parse(arguments.empty() ? "{}" : arguments, nullptr);
  if (args.is_object()) {
    info.description = ArgString(args, "description");
    info.command = ArgString(args, "command");
  }
  return info;
}

void AddToolEntry(std::vector<ChatEntry>* entries, std::map<std::string, std::size_t>* tools, const std::string& call_id,
                  const std::string& name, const std::string& arguments) {
  ToolInfo info = ParseToolArgs(arguments);
  ChatEntry entry;
  entry.kind = ChatEntry::Kind::Tool;
  entry.title = Utf8ToWide(name);
  if (!info.description.empty()) entry.title += L" · " + Utf8ToWide(info.description);
  entry.text = Utf8ToWide(info.command);
  if (entry.text.empty() && !arguments.empty()) entry.text = Utf8ToWide(arguments);
  entries->push_back(entry);
  (*tools)[call_id] = entries->size() - 1;
}

void AppendToolOutput(std::vector<ChatEntry>* entries, std::map<std::string, std::size_t>* tools,
                      const std::string& call_id, const std::string& output) {
  auto it = tools->find(call_id);
  if (it == tools->end() || it->second >= entries->size()) return;
  ChatEntry& entry = (*entries)[it->second];
  if (!entry.detail.empty()) entry.detail += L"\n";
  entry.detail += Utf8ToWide(output);
}

std::vector<ChatEntry> EntriesFromSession(const Session& session) {
  std::vector<ChatEntry> entries;
  std::map<std::string, std::size_t> tools;
  bool anthropic = session.config.provider == "anthropic";
  bool chat = session.config.provider == "openai-chat";
  for (const Json& item : session.items) {
    std::string type = item["type"].as_string();
    std::string role = item["role"].as_string();
    if (chat && !type.empty() && type != "message") {
      // Chat items normally have no type.
    }
    if (type == "message" && role == "developer") continue;
    if (type == "reasoning") {
      std::string summary;
      if (item["summary"].is_array()) {
        for (const Json& part : item["summary"].array_items()) {
          std::string text = part["text"].as_string();
          if (!text.empty()) {
            if (!summary.empty()) summary += "\n";
            summary += text;
          }
        }
      }
      if (summary.empty() && item["content"].is_array()) {
        for (const Json& part : item["content"].array_items()) {
          std::string text = part["text"].as_string();
          if (!text.empty()) {
            if (!summary.empty()) summary += "\n";
            summary += text;
          }
        }
      }
      if (!summary.empty()) {
        ChatEntry entry;
        entry.kind = ChatEntry::Kind::Reasoning;
        entry.text = Utf8ToWide(summary);
        entries.push_back(entry);
      }
      continue;
    }
    if (type == "function_call") {
      AddToolEntry(&entries, &tools, item["call_id"].as_string(), item["name"].as_string(),
                   item["arguments"].as_string());
      continue;
    }
    if (type == "function_call_output") {
      AppendToolOutput(&entries, &tools, item["call_id"].as_string(), item["output"].as_string());
      continue;
    }
    if (type == "message" && role == "user") {
      std::string text = TextOf(item["content"]);
      if (text.empty()) continue;
      ChatEntry entry;
      entry.kind = (StartsWith(text, "[harness]") || IsStatusLine(text)) ? ChatEntry::Kind::Notice
                                                                         : ChatEntry::Kind::User;
      entry.text = Utf8ToWide(IsStatusLine(text) ? "" : text);
      if (!entry.text.empty()) entries.push_back(entry);
      continue;
    }
    if (type == "message" && role == "assistant") {
      std::string text = TextOf(item["content"]);
      if (!text.empty()) {
        ChatEntry entry;
        entry.kind = ChatEntry::Kind::Assistant;
        entry.text = Utf8ToWide(text);
        entries.push_back(entry);
      }
      continue;
    }
    if (chat) {
      if (role == "user") {
        std::string text = TextOf(item["content"]);
        if (text.empty()) continue;
        ChatEntry entry;
        bool harness = StartsWith(text, "[harness]");
        if (harness && IsStatusLine(text)) continue;
        entry.kind = harness ? ChatEntry::Kind::Notice : ChatEntry::Kind::User;
        entry.text = Utf8ToWide(text);
        entries.push_back(entry);
      } else if (role == "assistant") {
        std::string reasoning = item["reasoning_content"].as_string();
        if (!reasoning.empty()) {
          ChatEntry entry;
          entry.kind = ChatEntry::Kind::Reasoning;
          entry.text = Utf8ToWide(reasoning);
          entries.push_back(entry);
        }
        std::string text = TextOf(item["content"]);
        if (!text.empty()) {
          ChatEntry entry;
          entry.kind = ChatEntry::Kind::Assistant;
          entry.text = Utf8ToWide(text);
          entries.push_back(entry);
        }
        if (item["tool_calls"].is_array()) {
          for (const Json& call : item["tool_calls"].array_items()) {
            AddToolEntry(&entries, &tools, call["id"].as_string(), call["function"]["name"].as_string(),
                         call["function"]["arguments"].as_string());
          }
        }
      } else if (role == "tool") {
        AppendToolOutput(&entries, &tools, item["tool_call_id"].as_string(), TextOf(item["content"]));
      }
      continue;
    }
    if (anthropic) {
      const Json& content = item["content"];
      if (!content.is_array()) continue;
      if (role == "user") {
        bool only_results = !content.empty();
        for (const Json& block : content.array_items()) {
          std::string block_type = block["type"].as_string();
          if (block_type != "tool_result") only_results = false;
        }
        if (!only_results) {
          std::string text = TextOf(content);
          if (!text.empty()) {
            ChatEntry entry;
            entry.kind = StartsWith(text, "[harness]") ? ChatEntry::Kind::Notice : ChatEntry::Kind::User;
            if (IsStatusLine(text)) entry.text.clear();
            else entry.text = Utf8ToWide(text);
            if (!entry.text.empty()) entries.push_back(entry);
          }
        }
        for (const Json& block : content.array_items()) {
          if (block["type"].as_string() == "tool_result") {
            AppendToolOutput(&entries, &tools, block["tool_use_id"].as_string(),
                             block["content"].is_string() ? block["content"].as_string() : TextOf(block["content"]));
          }
        }
      } else if (role == "assistant") {
        for (const Json& block : content.array_items()) {
          std::string block_type = block["type"].as_string();
          if (block_type == "thinking") {
            ChatEntry entry;
            entry.kind = ChatEntry::Kind::Reasoning;
            entry.text = Utf8ToWide(block["thinking"].as_string());
            if (!entry.text.empty()) entries.push_back(entry);
          } else if (block_type == "text") {
            ChatEntry entry;
            entry.kind = ChatEntry::Kind::Assistant;
            entry.text = Utf8ToWide(block["text"].as_string());
            if (!entry.text.empty()) entries.push_back(entry);
          } else if (block_type == "tool_use") {
            AddToolEntry(&entries, &tools, block["id"].as_string(), block["name"].as_string(),
                         block["input"].dump(-1));
          }
        }
      }
    }
  }
  if (entries.empty()) {
    ChatEntry welcome;
    welcome.kind = ChatEntry::Kind::Notice;
    welcome.text = L"Feather is ready. Give the model a task below. It has one shell, its own transcript, and a "
                   L"meter; everything else is its decision.";
    entries.push_back(welcome);
  }
  return entries;
}

}  // namespace

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() {
  if (agent_) {
    agent_->Stop();
    agent_->Wait();
  }
}

bool MainWindow::Create(HINSTANCE instance, int show_command) {
  instance_ = instance;
  LoadUiState();

  WNDCLASSEXW wc;
  std::memset(&wc, 0, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = &MainWindow::WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_FEATHER));
  wc.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(IDI_FEATHER));
  wc.hbrBackground = nullptr;
  wc.lpszClassName = kMainClass;
  RegisterClassExW(&wc);

  int x = CW_USEDEFAULT;
  int y = CW_USEDEFAULT;
  int width = theme::Scale(1120);
  int height = theme::Scale(780);
  RECT work = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  int work_left = static_cast<int>(work.left);
  int work_top = static_cast<int>(work.top);
  int work_width = static_cast<int>(work.right - work.left);
  int work_height = static_cast<int>(work.bottom - work.top);
  width = std::min(width, std::max(theme::Scale(640), work_width - theme::Scale(48)));
  height = std::min(height, std::max(theme::Scale(480), work_height - theme::Scale(48)));
  if (has_startup_bounds_) {
    x = static_cast<int>(startup_bounds_.left);
    y = static_cast<int>(startup_bounds_.top);
    width = static_cast<int>(startup_bounds_.right - startup_bounds_.left);
    height = static_cast<int>(startup_bounds_.bottom - startup_bounds_.top);
    width = std::max(theme::Scale(640), std::min(width, work_width));
    height = std::max(theme::Scale(480), std::min(height, work_height));
    x = std::max(work_left, std::min(x, work_left + work_width - width));
    y = std::max(work_top, std::min(y, work_top + work_height - height));
  } else {
    x = work_left + std::max(0, (work_width - width) / 2);
    y = work_top + std::max(0, (work_height - height) / 2);
  }
  hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, kMainClass, L"Feather",
                          WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, x, y, width, height,
                          nullptr, nullptr, instance, this);
  if (!hwnd_) return false;
  ShowWindow(hwnd_, show_command);
  UpdateWindow(hwnd_);
  SetFocus(input_edit_);
  return true;
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    MainWindow* window = reinterpret_cast<MainWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    window->hwnd_ = hwnd;
  }
  MainWindow* window = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!window) return DefWindowProcW(hwnd, message, wparam, lparam);
  return window->HandleMessage(message, wparam, lparam);
}

LRESULT CALLBACK MainWindow::EditProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  MainWindow* self = reinterpret_cast<MainWindow*>(GetPropW(hwnd, L"FeatherMain"));
  if (!self || !self->edit_proc_) return DefWindowProcW(hwnd, message, wparam, lparam);
  if (message == WM_KEYDOWN) {
    if (wparam == VK_RETURN) {
      if ((GetKeyState(VK_SHIFT) & 0x8000) == 0) {
        PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(ID_SEND, BN_CLICKED), 0);
        return 0;
      }
    } else if (wparam == VK_ESCAPE) {
      PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(ID_STOP, BN_CLICKED), 0);
      return 0;
    }
  }
  if (message == WM_PAINT) {
    LRESULT result = CallWindowProcW(self->edit_proc_, hwnd, message, wparam, lparam);
    if (GetWindowTextLengthW(hwnd) == 0) {
      HDC dc = GetDC(hwnd);
      RECT rect;
      GetClientRect(hwnd, &rect);
      rect.left += theme::Scale(8);
      rect.top += theme::Scale(6);
      rect.right -= theme::Scale(8);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, theme::Muted());
      HFONT font = theme::UiFont(12);
      HFONT old = static_cast<HFONT>(SelectObject(dc, font));
      DrawTextW(dc, L"Message Feather…\r\nEnter to send · Shift+Enter for a new line", -1, &rect,
                DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
      SelectObject(dc, old);
      ReleaseDC(hwnd, dc);
    }
    return result;
  }
  return CallWindowProcW(self->edit_proc_, hwnd, message, wparam, lparam);
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_CREATE:
      OnCreate();
      return 0;
    case WM_SIZE:
      OnSize();
      return 0;
    case WM_PAINT:
      OnPaint();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_COMMAND:
      OnCommand(wparam, lparam);
      return 0;
    case WM_NOTIFY:
      OnNotify(lparam);
      return 0;
    case WM_MEASUREITEM:
      OnMeasureItem(lparam);
      return TRUE;
    case WM_DRAWITEM:
      OnDrawItem(lparam);
      return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      HWND control = reinterpret_cast<HWND>(lparam);
      SetBkMode(dc, TRANSPARENT);
      COLORREF background = theme::Bg();
      COLORREF foreground = theme::Text();
      if (control == brand_label_) {
        background = theme::Sidebar();
        foreground = theme::Accent();
      } else if (control == sessions_label_ || control == footer_label_) {
        background = theme::Sidebar();
        foreground = theme::Muted();
      } else if (control == path_label_ || control == hint_label_) {
        foreground = theme::Muted();
      } else if (control == title_label_) {
        foreground = theme::Text();
      } else if (control == new_button_) {
        background = theme::Sidebar();
        foreground = theme::Text();
      }
      SetTextColor(dc, foreground);
      SetBkColor(dc, background);
      return reinterpret_cast<LRESULT>(theme::Brush(background));
    }
    case WM_CTLCOLORLISTBOX: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, theme::Text());
      SetBkColor(dc, theme::Sidebar());
      return reinterpret_cast<LRESULT>(theme::Brush(theme::Sidebar()));
    }
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, theme::Text());
      SetBkColor(dc, RGB(255, 255, 255));
      return reinterpret_cast<LRESULT>(theme::Brush(RGB(255, 255, 255)));
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lparam);
      info->ptMinTrackSize.x = theme::Scale(640);
      info->ptMinTrackSize.y = theme::Scale(480);
      return 0;
    }
    case WM_SETFOCUS:
      if (input_edit_ && !running_) SetFocus(input_edit_);
      return 0;
    case WM_INITMENUPOPUP:
      if (GetMenu(hwnd_)) {
        CheckMenuItem(GetMenu(hwnd_), ID_SHOW_REASONING_MENU,
                      MF_BYCOMMAND | (show_reasoning_ ? MF_CHECKED : MF_UNCHECKED));
        EnableMenuItem(GetMenu(hwnd_), ID_STOP, MF_BYCOMMAND | (running_ ? MF_ENABLED : MF_GRAYED));
      }
      return 0;
    case kDeltaMessage:
      OnDeltaNotify();
      return 0;
    case kStatusMessage:
      OnStatusNotify(lparam);
      return 0;
    case kTurnEndMessage:
      OnTurnEndNotify(lparam);
      return 0;
    case kToolStartMessage:
      OnToolStartNotify(lparam);
      return 0;
    case kToolEndMessage:
      OnToolEndNotify(lparam);
      return 0;
    case WM_CLOSE:
      OnClose();
      return 0;
    case WM_DESTROY:
      OnDestroy();
      return 0;
  }
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void MainWindow::OnCreate() {
  InitCommonControls();
  BuildMenu();
  CreateChildren();
  ApplyFonts();
  RefreshSessions();
  EnsureActiveWorkspace();
  if (!selected_id_.empty() && PathExists(SessionDir(selected_id_))) {
    LoadSession(selected_id_);
  } else {
    std::vector<SessionInfo> workspace_sessions = SessionsInWorkspace(active_workspace_id_);
    if (!workspace_sessions.empty()) {
      LoadSession(workspace_sessions.front().id);
    } else {
      NewSession();
    }
  }
  chat_.SetShowReasoning(show_reasoning_);
  RefreshModelCombo();
  if (session_.config.model.empty() && !model_choices_.empty() && !running_) ApplyModelChoice(0);
  RefreshEffortCombo();
  SetBusy(false);
}

void MainWindow::BuildMenu() {
  HMENU menu = CreateMenu();
  HMENU file = CreatePopupMenu();
  AppendMenuW(file, MF_STRING, ID_NEW_SESSION, L"&New Session\tCtrl+N");
  AppendMenuW(file, MF_STRING, ID_OPEN_FOLDER, L"Add or Switch &Workspace…\tCtrl+O");
  AppendMenuW(file, MF_STRING, ID_OPEN_WORKSPACE_FOLDER, L"Open Workspace &Folder\tCtrl+Shift+O");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, ID_SETTINGS, L"&Settings…\tCtrl+,");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, ID_EXIT, L"E&xit\tCtrl+Q");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");

  HMENU edit = CreatePopupMenu();
  AppendMenuW(edit, MF_STRING, ID_COPY_CONVERSATION, L"&Copy Conversation\tCtrl+Shift+C");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), L"&Edit");

  HMENU session = CreatePopupMenu();
  AppendMenuW(session, MF_STRING, ID_STOP, L"&Stop Turn\tEsc");
  AppendMenuW(session, MF_STRING, ID_RELOAD_SESSION, L"&Reload Session");
  AppendMenuW(session, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(session, MF_STRING, ID_OPEN_SESSION_FOLDER, L"Open Session &Folder");
  AppendMenuW(session, MF_STRING, ID_DELETE_SESSION, L"&Delete Session…");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(session), L"&Session");

  HMENU view = CreatePopupMenu();
  AppendMenuW(view, MF_STRING | (show_reasoning_ ? MF_CHECKED : 0), ID_SHOW_REASONING_MENU, L"Show &Reasoning");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");

  HMENU help = CreatePopupMenu();
  AppendMenuW(help, MF_STRING, ID_REVEAL_DATA, L"Open &Data Folder");
  AppendMenuW(help, MF_STRING, ID_ABOUT, L"&About Feather");
  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"&Help");
  SetMenu(hwnd_, menu);
}

void MainWindow::CreateChildren() {
  brand_label_ = CreateWindowExW(0, L"STATIC", L"Feather", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_,
                                 nullptr, instance_, nullptr);
  sessions_label_ = CreateWindowExW(0, L"STATIC", L"WORKSPACES", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0,
                                    0, 0, hwnd_, nullptr, instance_, nullptr);
  new_button_ = CreateWindowExW(0, L"BUTTON", L"New session", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                                0, 0, 0, hwnd_, reinterpret_cast<HMENU>(ID_NEW_SESSION), instance_, nullptr);
  session_tree_ = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_LINESATROOT |
                                      TVS_HASLINES | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_NOHSCROLL,
                                  0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(kSessionTreeId), instance_, nullptr);
  footer_label_ = CreateWindowExW(0, L"STATIC",
                                  Utf8ToWide(std::string("Windows XP edition · v") + FEATHER_VERSION).c_str(),
                                  WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
  title_label_ = CreateWindowExW(0, L"STATIC", L"New session", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 0, 0,
                                 0, 0, hwnd_, nullptr, instance_, nullptr);
  path_label_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 0, 0, 0, 0,
                                hwnd_, nullptr, instance_, nullptr);
  folder_button_ = CreateWindowExW(0, L"BUTTON", L"Workspace…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                                   0, 0, 0, hwnd_, reinterpret_cast<HMENU>(ID_OPEN_FOLDER), instance_, nullptr);
  settings_button_ = CreateWindowExW(0, L"BUTTON", L"Settings", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                                     0, 0, 0, hwnd_, reinterpret_cast<HMENU>(ID_SETTINGS), instance_, nullptr);
  chat_view_ = chat_.Create(hwnd_, 1001);
  input_edit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN |
                                    WS_VSCROLL,
                                0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(2001), instance_, nullptr);
  SetPropW(input_edit_, L"FeatherMain", this);
  edit_proc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(input_edit_, GWLP_WNDPROC,
                                                           reinterpret_cast<LONG_PTR>(&MainWindow::EditProc)));
  model_combo_ = CreateWindowExW(0, L"COMBOBOX", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 0, 0,
                                 hwnd_, reinterpret_cast<HMENU>(kModelComboId), instance_, nullptr);
  effort_combo_ = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 0, 0,
                                  hwnd_, reinterpret_cast<HMENU>(kEffortComboId), instance_, nullptr);
  send_button_ = CreateWindowExW(0, L"BUTTON", L"Send", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0,
                                 0, hwnd_, reinterpret_cast<HMENU>(ID_SEND), instance_, nullptr);
  stop_button_ = CreateWindowExW(0, L"BUTTON", L"Stop", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0,
                                 0, hwnd_, reinterpret_cast<HMENU>(ID_STOP), instance_, nullptr);
  hint_label_ = CreateWindowExW(0, L"STATIC", L"Enter to send · Shift+Enter for a new line",
                                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
  status_bar_ = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, hwnd_,
                                nullptr, instance_, nullptr);

  int parts[4] = {theme::Scale(330), theme::Scale(600), theme::Scale(730), -1};
  SendMessageW(status_bar_, SB_SETPARTS, 4, reinterpret_cast<LPARAM>(parts));
  SetWindowTheme(session_tree_, L"Explorer", nullptr);
}

void MainWindow::ApplyFonts() {
  HFONT brand = theme::UiFont(18, true);
  HFONT title = theme::UiFont(16, true);
  HFONT path = theme::UiFont(9);
  HFONT label = theme::UiFont(8, true);
  HFONT button = theme::UiFont(11);
  HFONT input = theme::UiFont(13);
  HFONT status = theme::UiFont(9);
  SendMessageW(brand_label_, WM_SETFONT, reinterpret_cast<WPARAM>(brand), TRUE);
  SendMessageW(sessions_label_, WM_SETFONT, reinterpret_cast<WPARAM>(label), TRUE);
  SendMessageW(footer_label_, WM_SETFONT, reinterpret_cast<WPARAM>(path), TRUE);
  SendMessageW(title_label_, WM_SETFONT, reinterpret_cast<WPARAM>(title), TRUE);
  SendMessageW(path_label_, WM_SETFONT, reinterpret_cast<WPARAM>(path), TRUE);
  SendMessageW(hint_label_, WM_SETFONT, reinterpret_cast<WPARAM>(path), TRUE);
  SendMessageW(new_button_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(folder_button_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(settings_button_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(send_button_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(stop_button_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(session_tree_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(model_combo_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(effort_combo_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
  SendMessageW(input_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(input), TRUE);
  SendMessageW(status_bar_, WM_SETFONT, reinterpret_cast<WPARAM>(status), TRUE);
}

void MainWindow::OnSize() {
  LayoutChildren();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::LayoutChildren() {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int width = rc.right - rc.left;
  int height = rc.bottom - rc.top;
  int status_height = theme::Scale(24);
  SendMessageW(status_bar_, WM_SIZE, 0, 0);
  GetWindowRect(status_bar_, &rc);
  status_height = rc.bottom - rc.top;
  int parts[4] = {width * 35 / 100, width * 65 / 100, width * 82 / 100, -1};
  SendMessageW(status_bar_, SB_SETPARTS, 4, reinterpret_cast<LPARAM>(parts));
  int sidebar = theme::Scale(230);
  int pad = theme::Scale(18);
  int list_top = theme::Scale(118);
  int footer_height = theme::Scale(28);

  SetWindowPos(brand_label_, nullptr, pad, theme::Scale(14), sidebar - pad * 2, theme::Scale(30),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(sessions_label_, nullptr, pad, theme::Scale(58), sidebar - pad * 2, theme::Scale(16),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(new_button_, nullptr, pad, theme::Scale(78), sidebar - pad * 2, theme::Scale(28),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(session_tree_, nullptr, theme::Scale(12), list_top, sidebar - theme::Scale(24),
               std::max(0, height - status_height - list_top - footer_height), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(footer_label_, nullptr, pad, height - status_height - footer_height + theme::Scale(6),
               sidebar - pad * 2, theme::Scale(18), SWP_NOZORDER | SWP_NOACTIVATE);

  int main_x = sidebar;
  int header_height = theme::Scale(64);
  int settings_width = theme::Scale(84);
  int folder_width = theme::Scale(92);
  int button_gap = theme::Scale(8);
  SetWindowPos(settings_button_, nullptr, width - theme::Scale(24) - settings_width, theme::Scale(14), settings_width,
               theme::Scale(28), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(folder_button_, nullptr, width - theme::Scale(24) - settings_width - button_gap - folder_width,
               theme::Scale(14), folder_width, theme::Scale(28), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(title_label_, nullptr, main_x + theme::Scale(24), theme::Scale(10),
               width - main_x - theme::Scale(24) * 2 - folder_width - settings_width - button_gap * 2,
               theme::Scale(26), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(path_label_, nullptr, main_x + theme::Scale(24), theme::Scale(37),
               width - main_x - theme::Scale(24) * 2, theme::Scale(20), SWP_NOZORDER | SWP_NOACTIVATE);

  int composer_height = theme::Scale(128);
  int chat_height = std::max(0, height - status_height - header_height - composer_height);
  SetWindowPos(chat_view_, nullptr, main_x, header_height, width - main_x, chat_height,
               SWP_NOZORDER | SWP_NOACTIVATE);
  int send_width = theme::Scale(84);
  int stop_width = theme::Scale(66);
  int right_width = theme::Scale(190);
  int edit_x = main_x + theme::Scale(24);
  int edit_y = header_height + chat_height + theme::Scale(10);
  int edit_width = std::max< int>(40, width - edit_x - theme::Scale(24) - right_width - theme::Scale(10));
  SetWindowPos(input_edit_, nullptr, edit_x, edit_y, edit_width, theme::Scale(84),
               SWP_NOZORDER | SWP_NOACTIVATE);
  int right_x = edit_x + edit_width + theme::Scale(10);
  SetWindowPos(model_combo_, nullptr, right_x, edit_y, right_width, theme::Scale(200),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(effort_combo_, nullptr, right_x, edit_y + theme::Scale(28), right_width, theme::Scale(150),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(stop_button_, nullptr, right_x, edit_y + theme::Scale(58), stop_width, theme::Scale(28),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(send_button_, nullptr, right_x + stop_width + theme::Scale(6), edit_y + theme::Scale(58), send_width,
               theme::Scale(28), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(hint_label_, nullptr, edit_x, edit_y + theme::Scale(88), edit_width, theme::Scale(16),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(status_bar_, nullptr, 0, height - status_height, width, status_height,
               SWP_NOZORDER | SWP_NOACTIVATE);
}

void MainWindow::OnPaint() {
  PAINTSTRUCT paint;
  HDC dc = BeginPaint(hwnd_, &paint);
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int width = rc.right - rc.left;
  int height = rc.bottom - rc.top;
  int sidebar = theme::Scale(230);
  int status_height = theme::Scale(24);

  FillRect(dc, &rc, theme::Brush(theme::Bg()));
  RECT side = {0, 0, sidebar, height};
  FillRect(dc, &side, theme::Brush(theme::Sidebar()));
  RECT divider = {sidebar - 1, 0, sidebar, height};
  FillRect(dc, &divider, theme::Brush(theme::Border()));

  int header_height = theme::Scale(64);
  RECT header = {sidebar, header_height - 1, width, header_height};
  FillRect(dc, &header, theme::Brush(theme::Border()));
  int composer_top = height - status_height - theme::Scale(128);
  RECT composer = {sidebar, composer_top, width, composer_top + 1};
  FillRect(dc, &composer, theme::Brush(theme::Border()));
  EndPaint(hwnd_, &paint);
}

void MainWindow::OnCommand(WPARAM wparam, LPARAM lparam) {
  (void)lparam;
  int id = LOWORD(wparam);
  int code = HIWORD(wparam);
  if (id == kModelComboId && code == CBN_SELCHANGE) {
    int index = static_cast<int>(SendMessageW(model_combo_, CB_GETCURSEL, 0, 0));
    ApplyModelChoice(index);
    return;
  }
  if (id == kEffortComboId && code == CBN_SELCHANGE) {
    ApplyReasoningChoice();
    return;
  }
  switch (id) {
    case ID_NEW_SESSION: NewSession(); break;
    case ID_OPEN_FOLDER: OpenFolder(); break;
    case ID_OPEN_WORKSPACE_FOLDER: OpenWorkspaceFolder(); break;
    case ID_SETTINGS: OpenSettings(); break;
    case ID_SEND: SendMessageText(); break;
    case ID_STOP: StopTurn(); break;
    case ID_EXIT:
      if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
      break;
    case ID_COPY_CONVERSATION: chat_.CopyAll(); break;
    case ID_REVEAL_DATA: RevealDataFolder(); break;
    case ID_ABOUT: ShowAbout(); break;
    case ID_RELOAD_SESSION:
      if (!running_ && !selected_id_.empty()) LoadSession(selected_id_);
      break;
    case ID_OPEN_SESSION_FOLDER:
      if (!session_.dir.empty()) RevealInExplorer(session_.dir);
      break;
    case ID_DELETE_SESSION: {
      if (running_ || session_.id.empty()) break;
      std::wstring prompt = L"Delete the session \"" + Utf8ToWide(session_.title) +
                            L"\" and all of its logs?\n\nThis cannot be undone.";
      if (MessageBoxW(hwnd_, prompt.c_str(), L"Delete session", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        break;
      }
      std::string deleted_id = session_.id;
      selected_id_.clear();
      if (agent_) {
        agent_->Wait();
        agent_.reset();
      }
      Session::Delete(deleted_id);
      session_ = Session();
      RefreshSessions();
      std::vector<SessionInfo> workspace_sessions = SessionsInWorkspace(active_workspace_id_);
      if (!workspace_sessions.empty()) LoadSession(workspace_sessions.front().id);
      else NewSession();
      break;
    }
    case ID_SHOW_REASONING_MENU:
      show_reasoning_ = !show_reasoning_;
      app_settings_.show_reasoning = show_reasoning_;
      app_settings_.Save(SettingsPath());
      chat_.SetShowReasoning(show_reasoning_);
      break;
    default: break;
  }
}

void MainWindow::OnNotify(LPARAM lparam) {
  NMHDR* header = reinterpret_cast<NMHDR*>(lparam);
  if (!header) return;
  if (header->idFrom == kSessionTreeId && header->code == TVN_SELCHANGEDW) {
    OnTreeSelection(reinterpret_cast<NMTREEVIEWW*>(lparam));
  }
}

void MainWindow::OnMeasureItem(LPARAM lparam) {
  MEASUREITEMSTRUCT* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
  if (measure->CtlID == IDC_SESSION_LIST) {
    measure->itemHeight = static_cast<UINT>(theme::Scale(52));
  }
}

void MainWindow::OnDrawItem(LPARAM lparam) {
  DRAWITEMSTRUCT* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
  if (!item || item->CtlID != IDC_SESSION_LIST) return;
  if (item->itemID == static_cast<UINT>(-1)) return;
  if (item->itemID >= sessions_.size()) return;
  const SessionInfo& session = sessions_[static_cast<std::size_t>(item->itemID)];
  bool selected = (item->itemState & ODS_SELECTED) != 0;
  COLORREF background = selected ? theme::AccentSoft() : theme::Sidebar();
  HBRUSH brush = theme::Brush(background);
  FillRect(item->hDC, &item->rcItem, brush);

  RECT left = item->rcItem;
  left.right = left.left + theme::Scale(3);
  if (selected) FillRect(item->hDC, &left, theme::Brush(theme::Accent()));

  SetBkMode(item->hDC, TRANSPARENT);
  SetTextColor(item->hDC, selected ? theme::AccentDark() : theme::Text());
  HFONT title_font = theme::UiFont(11, selected);
  HFONT old = static_cast<HFONT>(SelectObject(item->hDC, title_font));
  RECT title_rect = item->rcItem;
  title_rect.left += theme::Scale(14);
  title_rect.right -= theme::Scale(22);
  title_rect.top += theme::Scale(7);
  title_rect.bottom = title_rect.top + theme::Scale(20);
  std::wstring title = Utf8ToWide(session.title.empty() ? "New session" : session.title);
  DrawTextW(item->hDC, title.c_str(), -1, &title_rect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

  SetTextColor(item->hDC, theme::Muted());
  HFONT sub_font = theme::UiFont(8);
  SelectObject(item->hDC, sub_font);
  RECT sub = item->rcItem;
  sub.left += theme::Scale(14);
  sub.right -= theme::Scale(14);
  sub.top = title_rect.bottom - theme::Scale(2);
  sub.bottom = sub.top + theme::Scale(16);
  std::wstring subtitle = Utf8ToWide(session.model);
  if (!session.provider.empty()) {
    subtitle += L" · ";
    subtitle += ProviderLabel(session.provider);
  }
  std::string when = FormatLocalTime(session.updated, L"%m-%d %H:%M");
  if (!when.empty()) {
    subtitle += L" · ";
    subtitle += Utf8ToWide(when);
  }
  DrawTextW(item->hDC, subtitle.c_str(), -1, &sub, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(item->hDC, old);

  if (session.status == "running" || session.status == "error") {
    HBRUSH dot = theme::Brush(session.status == "error" ? theme::ErrorText() : theme::Accent());
    HGDIOBJ old_brush = SelectObject(item->hDC, dot);
    HPEN pen = CreatePen(PS_SOLID, 1, session.status == "error" ? theme::ErrorText() : theme::Accent());
    HGDIOBJ old_pen = SelectObject(item->hDC, pen);
    int cx = item->rcItem.right - theme::Scale(12);
    int cy = item->rcItem.top + theme::Scale(17);
    Ellipse(item->hDC, cx - theme::Scale(3), cy - theme::Scale(3), cx + theme::Scale(3), cy + theme::Scale(3));
    SelectObject(item->hDC, old_pen);
    SelectObject(item->hDC, old_brush);
    DeleteObject(pen);
  }
}

void MainWindow::RefreshSessions() {
  sessions_ = Session::List();
  RefreshTree();
}

void MainWindow::RefreshTree() {
  if (!session_tree_) return;
  suppress_tree_select_ = true;
  TreeView_DeleteAllItems(session_tree_);
  tree_nodes_.clear();
  tree_items_.clear();

  auto insert = [&](HTREEITEM parent, const std::wstring& text, bool workspace, const std::string& id,
                    bool children) -> HTREEITEM {
    TreeNodeData data;
    data.workspace = workspace;
    data.id = id;
    tree_nodes_.push_back(data);
    TVINSERTSTRUCTW insert_item;
    std::memset(&insert_item, 0, sizeof(insert_item));
    insert_item.hParent = parent;
    insert_item.hInsertAfter = TVI_LAST;
    TVITEMW item;
    std::memset(&item, 0, sizeof(item));
    item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
    item.pszText = const_cast<wchar_t*>(text.c_str());
    item.lParam = static_cast<LPARAM>(tree_nodes_.size() - 1);
    item.cChildren = children ? 1 : 0;
    insert_item.item = item;
    HTREEITEM handle = TreeView_InsertItem(session_tree_, &insert_item);
    tree_items_.push_back(handle);
    return handle;
  };

  for (const WorkspaceSpec& workspace : app_settings_.workspaces) {
    std::vector<SessionInfo> items = SessionsInWorkspace(workspace.id);
    HTREEITEM root = insert(TVI_ROOT, theme::Elide(Utf8ToWide(workspace.name), 30), true, workspace.id, !items.empty());
    for (const SessionInfo& session : items) {
      insert(root, theme::Elide(Utf8ToWide(session.title.empty() ? "New session" : session.title), 32), false,
             session.id, false);
    }
    TreeView_Expand(session_tree_, root, TVE_EXPAND);
  }

  std::vector<SessionInfo> others = SessionsInWorkspace(WideToUtf8(kOtherWorkspace));
  if (!others.empty()) {
    HTREEITEM root = insert(TVI_ROOT, L"Other", true, WideToUtf8(kOtherWorkspace), true);
    for (const SessionInfo& session : others) {
      insert(root, theme::Elide(Utf8ToWide(session.title.empty() ? "New session" : session.title), 32), false,
             session.id, false);
    }
    TreeView_Expand(session_tree_, root, TVE_EXPAND);
  }

  suppress_tree_select_ = false;
  if (!selected_id_.empty()) {
    SelectTreeSession(selected_id_);
  } else if (!active_workspace_id_.empty()) {
    SelectTreeWorkspace(active_workspace_id_);
  }
}

void MainWindow::SelectTreeSession(const std::string& id) {
  for (std::size_t i = 0; i < tree_nodes_.size(); ++i) {
    if (tree_nodes_[i].workspace || tree_nodes_[i].id != id) continue;
    HTREEITEM item = tree_items_[i];
    HTREEITEM parent = TreeView_GetParent(session_tree_, item);
    if (parent) TreeView_Expand(session_tree_, parent, TVE_EXPAND);
    suppress_tree_select_ = true;
    TreeView_SelectItem(session_tree_, item);
    TreeView_EnsureVisible(session_tree_, item);
    suppress_tree_select_ = false;
    return;
  }
}

void MainWindow::SelectTreeWorkspace(const std::string& id) {
  for (std::size_t i = 0; i < tree_nodes_.size(); ++i) {
    if (!tree_nodes_[i].workspace || tree_nodes_[i].id != id) continue;
    suppress_tree_select_ = true;
    TreeView_SelectItem(session_tree_, tree_items_[i]);
    TreeView_Expand(session_tree_, tree_items_[i], TVE_EXPAND);
    suppress_tree_select_ = false;
    return;
  }
}

std::string MainWindow::WorkspaceIdForSession(const SessionInfo& info) const {
  if (!info.workspace_id.empty() && app_settings_.FindWorkspace(info.workspace_id)) return info.workspace_id;
  const WorkspaceSpec* by_path = app_settings_.FindWorkspaceByPath(info.cwd);
  if (by_path) return by_path->id;
  return WideToUtf8(kOtherWorkspace);
}

std::vector<SessionInfo> MainWindow::SessionsInWorkspace(const std::string& workspace_id) const {
  std::vector<SessionInfo> result;
  for (const SessionInfo& session : sessions_) {
    if (WorkspaceIdForSession(session) == workspace_id) result.push_back(session);
  }
  return result;
}

const WorkspaceSpec* MainWindow::ActiveWorkspace() const {
  const WorkspaceSpec* workspace = app_settings_.FindWorkspace(active_workspace_id_);
  if (workspace) return workspace;
  if (!app_settings_.workspaces.empty()) return &app_settings_.workspaces.front();
  return nullptr;
}

std::string MainWindow::ActiveWorkspacePath() const {
  const WorkspaceSpec* workspace = ActiveWorkspace();
  return workspace ? workspace->path : std::string();
}

void MainWindow::EnsureActiveWorkspace() {
  if (app_settings_.workspaces.empty()) {
    active_workspace_id_ = app_settings_.EnsureDefaultWorkspace();
  } else if (!app_settings_.FindWorkspace(active_workspace_id_)) {
    active_workspace_id_ = app_settings_.FindWorkspace(app_settings_.selected_workspace)
                               ? app_settings_.selected_workspace
                               : app_settings_.workspaces.front().id;
  }
  app_settings_.selected_workspace = active_workspace_id_;
}

void MainWindow::OnTreeSelection(NMTREEVIEWW* info) {
  if (!info || suppress_tree_select_ || running_) return;
  TVITEMW item = info->itemNew;
  item.mask = TVIF_PARAM;
  if (!TreeView_GetItem(session_tree_, &item)) return;
  std::size_t index = static_cast<std::size_t>(item.lParam);
  if (index >= tree_nodes_.size()) return;
  const TreeNodeData& node = tree_nodes_[index];
  if (node.workspace) {
    active_workspace_id_ = node.id;
    app_settings_.selected_workspace = node.id;
    app_settings_.Save(SettingsPath());
    std::vector<SessionInfo> items = SessionsInWorkspace(node.id);
    if (!items.empty()) {
      LoadSession(items.front().id);
    } else if (node.id == WideToUtf8(kOtherWorkspace)) {
      EnsureActiveWorkspace();
      NewSession();
    } else {
      NewSession();
    }
  } else {
    for (const SessionInfo& session : sessions_) {
      if (session.id == node.id && WorkspaceIdForSession(session) != WideToUtf8(kOtherWorkspace)) {
        active_workspace_id_ = WorkspaceIdForSession(session);
        app_settings_.selected_workspace = active_workspace_id_;
        break;
      }
    }
    LoadSession(node.id);
  }
}

void MainWindow::LoadSession(const std::string& id) {
  if (running_) return;
  Session next;
  if (!next.Load(id)) {
    MessageBoxW(hwnd_, L"That session could not be loaded.", L"Feather", MB_OK | MB_ICONWARNING);
    return;
  }
  if (agent_) {
    agent_->Wait();
    agent_.reset();
  }
  session_ = std::move(next);
  selected_id_ = session_.id;
  if (!session_.config.workspace_id.empty() && app_settings_.FindWorkspace(session_.config.workspace_id)) {
    active_workspace_id_ = session_.config.workspace_id;
  } else if (const WorkspaceSpec* workspace = app_settings_.FindWorkspaceByPath(session_.config.workdir)) {
    active_workspace_id_ = workspace->id;
    session_.config.workspace_id = workspace->id;
  }
  if (!active_workspace_id_.empty()) {
    app_settings_.selected_workspace = active_workspace_id_;
    app_settings_.Save(SettingsPath());
  }

  const ProviderSpec* provider = app_settings_.FindProvider(session_.config.provider_id);
  const ModelSpec* model = provider ? app_settings_.FindModel(provider->id, session_.config.model_id) : nullptr;
  if (!provider || !model) {
    for (const ProviderSpec& candidate : app_settings_.providers) {
      if (candidate.protocol != session_.config.provider) continue;
      if (!session_.config.api_base.empty() && candidate.base_url != session_.config.api_base) continue;
      for (const ModelSpec& candidate_model : candidate.models) {
        if (candidate_model.name != session_.config.model) continue;
        provider = &candidate;
        model = &candidate_model;
        session_.config.provider_id = candidate.id;
        session_.config.model_id = candidate_model.id;
        break;
      }
      if (provider && model) break;
    }
  }
  if (provider && model && (session_.items.empty() || provider->protocol == session_.config.provider)) {
    const std::string reasoning = session_.config.reasoning_effort;
    ApplyProviderToConfig(*provider, *model, reasoning, &session_.config);
    session_.config.workspace_id = active_workspace_id_;
    session_.SaveConfig();
  }

  agent_ = std::make_unique<Agent>(&session_, this);
  agent_->Start();
  running_ = false;
  SetBusy(false);
  RefreshSessions();
  SelectTreeSession(selected_id_);
  RefreshModelCombo();
  if (session_.config.model.empty() && !model_choices_.empty() && !running_) ApplyModelChoice(0);
  RefreshEffortCombo();
  RebuildChatFromSession();
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
  SetFocus(input_edit_);
}

void MainWindow::NewSession(const ModelChoice* choice) {
  if (running_) return;
  EnsureActiveWorkspace();
  const WorkspaceSpec* workspace = ActiveWorkspace();
  if (!workspace) {
    MessageBoxW(hwnd_, L"Add a workspace in Settings first.", L"Feather", MB_OK | MB_ICONINFORMATION);
    return;
  }

  ModelChoice selected;
  bool has_model = false;
  if (choice && !choice->model_name.empty()) {
    selected = *choice;
    has_model = true;
  } else if (!model_choices_.empty()) {
    int current = CurrentModelChoiceIndex();
    selected = current >= 0 ? model_choices_[static_cast<std::size_t>(current)] : model_choices_.front();
    has_model = !selected.model_name.empty();
  }
  if (!has_model) {
    bool exact = false;
    for (const ProviderSpec& provider : app_settings_.providers) {
      for (const ModelSpec& model : provider.models) {
        if (session_.config.provider_id == provider.id &&
            (session_.config.model_id == model.id || session_.config.model == model.name)) {
          selected.provider_id = provider.id;
          selected.provider_name = provider.name;
          selected.protocol = provider.protocol;
          selected.base_url = provider.base_url;
          selected.api_key_env = provider.api_key_env;
          selected.model_id = model.id;
          selected.model_name = model.name;
          selected.context_window = model.context_window;
          selected.reasoning_levels = model.reasoning_levels;
          has_model = true;
          exact = true;
          break;
        }
      }
      if (exact) break;
    }
    if (!has_model) {
      for (const ProviderSpec& provider : app_settings_.providers) {
        if (provider.models.empty()) continue;
        const ModelSpec& model = provider.models.front();
        selected.provider_id = provider.id;
        selected.provider_name = provider.name;
        selected.protocol = provider.protocol;
        selected.base_url = provider.base_url;
        selected.api_key_env = provider.api_key_env;
        selected.model_id = model.id;
        selected.model_name = model.name;
        selected.context_window = model.context_window;
        selected.reasoning_levels = model.reasoning_levels;
        has_model = true;
        break;
      }
    }
  }

  Config cfg;
  if (has_model) {
    cfg.provider_id = selected.provider_id;
    cfg.model_id = selected.model_id;
    cfg.provider = selected.protocol;
    cfg.api_base = selected.base_url;
    cfg.api_key_env = selected.api_key_env;
    cfg.model = selected.model_name;
    cfg.context_window = selected.context_window;
    cfg.reasoning_levels = selected.reasoning_levels;
    cfg.reasoning_effort = session_.config.reasoning_effort;
    bool found = false;
    for (const std::string& level : cfg.reasoning_levels) {
      if (level == cfg.reasoning_effort) found = true;
    }
    if (!found) cfg.reasoning_effort = cfg.reasoning_levels.empty() ? "medium" : cfg.reasoning_levels.front();
  } else {
    cfg.provider.clear();
    cfg.model.clear();
    cfg.model_id.clear();
    cfg.provider_id.clear();
    cfg.api_base.clear();
    cfg.api_key_env.clear();
  }
  cfg.workdir = workspace->path;
  cfg.workspace_id = workspace->id;
  cfg.show_reasoning = app_settings_.show_reasoning;
  cfg.stream = app_settings_.stream;
  cfg.compaction_enabled = app_settings_.compaction_enabled;
  cfg.cmd_timeout_s = app_settings_.cmd_timeout_s;
  cfg.stream_idle_timeout_ms = app_settings_.stream_idle_timeout_ms;

  Session next;
  if (!next.Create(cfg, cfg.workdir)) {
    MessageBoxW(hwnd_, L"Feather could not create a session in the data folder.", L"Feather", MB_OK | MB_ICONERROR);
    return;
  }
  if (agent_) {
    agent_->Wait();
    agent_.reset();
  }
  session_ = std::move(next);
  selected_id_ = session_.id;
  active_workspace_id_ = workspace->id;
  app_settings_.selected_workspace = active_workspace_id_;
  app_settings_.Save(SettingsPath());
  agent_ = std::make_unique<Agent>(&session_, this);
  agent_->Start();
  running_ = false;
  SetBusy(false);
  RefreshSessions();
  SelectTreeSession(selected_id_);
  RefreshModelCombo();
  if (session_.config.model.empty() && !model_choices_.empty() && !running_) ApplyModelChoice(0);
  RefreshEffortCombo();
  RebuildChatFromSession();
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
  SetFocus(input_edit_);
}

void MainWindow::SendMessageText() {
  if (running_ || !agent_) return;
  if (session_.config.model.empty()) {
    MessageBoxW(hwnd_, L"No model is configured. Open Settings → Models to add a provider and a model.",
                L"Feather", MB_OK | MB_ICONINFORMATION);
    return;
  }
  std::wstring text = TrimWide(EditText());
  if (text.empty()) return;
  SetWindowTextW(input_edit_, L"");
  ChatEntry entry;
  entry.kind = ChatEntry::Kind::User;
  entry.text = text;
  chat_.FinalizeStreaming();
  chat_.AddEntry(entry);
  running_ = true;
  SetBusy(true);
  SetStatusText(L"Working…");
  if (!agent_->Send(WideToUtf8(text))) {
    running_ = false;
    SetBusy(false);
  }
}

void MainWindow::StopTurn() {
  if (!running_ || !agent_) return;
  agent_->Stop();
  SetStatusText(L"Stopping…");
  EnableWindow(stop_button_, FALSE);
}

void MainWindow::OpenFolder() {
  if (running_) return;
  BROWSEINFOW browse;
  std::memset(&browse, 0, sizeof(browse));
  browse.hwndOwner = hwnd_;
  browse.lpszTitle = L"Choose a workspace folder";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
  PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
  if (!item) return;
  wchar_t path[MAX_PATH];
  std::wstring folder;
  if (SHGetPathFromIDListW(item, path)) folder = path;
  CoTaskMemFree(item);
  if (folder.empty()) return;
  std::string utf8 = WideToUtf8(folder);
  WorkspaceSpec* workspace = app_settings_.FindWorkspaceByPath(utf8);
  if (!workspace) {
    WorkspaceSpec created;
    created.id = NewId();
    std::wstring name = PathFileName(folder);
    created.name = name.empty() ? "Workspace" : WideToUtf8(name);
    created.path = utf8;
    app_settings_.workspaces.push_back(created);
    workspace = &app_settings_.workspaces.back();
  }
  active_workspace_id_ = workspace->id;
  app_settings_.selected_workspace = workspace->id;
  app_settings_.Save(SettingsPath());
  RefreshSessions();
  std::vector<SessionInfo> items = SessionsInWorkspace(active_workspace_id_);
  if (!items.empty()) {
    LoadSession(items.front().id);
  } else {
    NewSession();
  }
}

void MainWindow::RefreshModelCombo() {
  if (!model_combo_) return;
  model_choices_.clear();
  SendMessageW(model_combo_, CB_RESETCONTENT, 0, 0);
  for (const ProviderSpec& provider : app_settings_.providers) {
    for (const ModelSpec& model : provider.models) {
      ModelChoice choice;
      choice.provider_id = provider.id;
      choice.provider_name = provider.name;
      choice.protocol = provider.protocol;
      choice.base_url = provider.base_url;
      choice.api_key_env = provider.api_key_env;
      choice.model_id = model.id;
      choice.model_name = model.name;
      choice.context_window = model.context_window;
      choice.reasoning_levels = model.reasoning_levels;
      std::wstring label = Utf8ToWide(provider.name) + L" / " + Utf8ToWide(model.name);
      SendMessageW(model_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
      model_choices_.push_back(std::move(choice));
    }
  }
  int selected = CurrentModelChoiceIndex();
  if (selected < 0 && !session_.config.model.empty()) {
    ModelChoice current;
    current.provider_id = session_.config.provider_id;
    current.provider_name = "Current";
    current.protocol = session_.config.provider;
    current.base_url = session_.config.api_base;
    current.api_key_env = session_.config.api_key_env;
    current.model_id = session_.config.model_id.empty() ? session_.config.model : session_.config.model_id;
    current.model_name = session_.config.model;
    current.context_window = session_.config.context_window;
    current.reasoning_levels = session_.config.reasoning_levels;
    if (current.reasoning_levels.empty()) current.reasoning_levels = DefaultReasoningLevels();
    std::wstring label = L"Current / " + Utf8ToWide(session_.config.model);
    SendMessageW(model_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    model_choices_.push_back(std::move(current));
    selected = static_cast<int>(model_choices_.size()) - 1;
  }
  if (selected < 0) {
    if (!model_choices_.empty()) {
      selected = 0;
    } else {
      SendMessageW(model_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"No model configured"));
      SendMessageW(model_combo_, CB_SETCURSEL, 0, 0);
      EnableWindow(model_combo_, FALSE);
      return;
    }
  }
  SendMessageW(model_combo_, CB_SETCURSEL, selected, 0);
  EnableWindow(model_combo_, !running_ && !model_choices_.empty());
}

void MainWindow::RefreshEffortCombo() {
  if (!effort_combo_) return;
  SendMessageW(effort_combo_, CB_RESETCONTENT, 0, 0);
  if (session_.config.model.empty() && session_.config.reasoning_levels.empty()) {
    SendMessageW(effort_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"—"));
    SendMessageW(effort_combo_, CB_SETCURSEL, 0, 0);
    EnableWindow(effort_combo_, FALSE);
    return;
  }
  std::vector<std::string> levels = session_.config.reasoning_levels;
  if (levels.empty()) {
    int index = CurrentModelChoiceIndex();
    if (index >= 0) levels = model_choices_[static_cast<std::size_t>(index)].reasoning_levels;
  }
  if (levels.empty()) levels = DefaultReasoningLevels();
  int selected = -1;
  for (std::size_t i = 0; i < levels.size(); ++i) {
    SendMessageW(effort_combo_, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(Utf8ToWide(levels[i]).c_str()));
    if (levels[i] == session_.config.reasoning_effort) selected = static_cast<int>(i);
  }
  if (selected < 0) {
    selected = 0;
    if (session_.config.reasoning_effort != levels.front()) {
      session_.config.reasoning_effort = levels.front();
      session_.SaveConfig();
      if (agent_ && !running_) agent_->ApplyConfig(session_.config);
    }
  }
  SendMessageW(effort_combo_, CB_SETCURSEL, selected, 0);
  EnableWindow(effort_combo_, !running_ && !session_.config.model.empty());
}

int MainWindow::CurrentModelChoiceIndex() const {
  for (std::size_t i = 0; i < model_choices_.size(); ++i) {
    const ModelChoice& choice = model_choices_[i];
    if (!session_.config.provider_id.empty() && choice.provider_id == session_.config.provider_id &&
        choice.protocol == session_.config.provider &&
        (choice.model_id == session_.config.model_id || choice.model_name == session_.config.model)) {
      return static_cast<int>(i);
    }
  }
  for (std::size_t i = 0; i < model_choices_.size(); ++i) {
    const ModelChoice& choice = model_choices_[i];
    if (choice.model_name == session_.config.model && choice.protocol == session_.config.provider) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

std::string MainWindow::CurrentReasoning() const {
  if (!session_.config.reasoning_effort.empty()) return session_.config.reasoning_effort;
  return session_.config.reasoning_levels.empty() ? "medium" : session_.config.reasoning_levels.front();
}

void MainWindow::ApplyModelChoice(int index) {
  if (running_ || index < 0 || index >= static_cast<int>(model_choices_.size())) return;
  const ModelChoice choice = model_choices_[static_cast<std::size_t>(index)];
  if (choice.model_name.empty()) return;
  if (!session_.config.provider.empty() && choice.protocol != session_.config.provider && !session_.items.empty()) {
    int answer = MessageBoxW(hwnd_,
                             L"Changing the API protocol needs a new session because the transcript formats differ.\n\n"
                             L"Create a new session with this model now?",
                             L"Feather", MB_YESNO | MB_ICONQUESTION);
    if (answer == IDYES) {
      ModelChoice copy = choice;
      NewSession(&copy);
    } else {
      RefreshModelCombo();
    }
    return;
  }
  session_.config.provider_id = choice.provider_id;
  session_.config.model_id = choice.model_id;
  session_.config.provider = choice.protocol;
  session_.config.api_base = choice.base_url;
  session_.config.api_key_env = choice.api_key_env;
  session_.config.model = choice.model_name;
  session_.config.context_window = choice.context_window;
  session_.config.reasoning_levels = choice.reasoning_levels;
  std::string reasoning = session_.config.reasoning_effort;
  bool found = false;
  for (const std::string& level : session_.config.reasoning_levels) {
    if (level == reasoning) found = true;
  }
  if (!found) reasoning = session_.config.reasoning_levels.empty() ? "medium" : session_.config.reasoning_levels.front();
  session_.config.reasoning_effort = reasoning;
  session_.SaveConfig();
  if (agent_ && !running_) agent_->ApplyConfig(session_.config);
  EnableWindow(send_button_, !running_ && !session_.config.model.empty());
  EnableWindow(effort_combo_, !running_ && !session_.config.model.empty());
  RefreshEffortCombo();
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
}

void MainWindow::ApplyReasoningChoice() {
  if (running_) return;
  int index = static_cast<int>(SendMessageW(effort_combo_, CB_GETCURSEL, 0, 0));
  if (index < 0) return;
  int length = static_cast<int>(SendMessageW(effort_combo_, CB_GETLBTEXTLEN, index, 0));
  if (length < 0) return;
  std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
  SendMessageW(effort_combo_, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(&text[0]));
  text.resize(static_cast<std::size_t>(length));
  session_.config.reasoning_effort = WideToUtf8(text);
  session_.SaveConfig();
  if (agent_ && !running_) agent_->ApplyConfig(session_.config);
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
}

void MainWindow::OpenSettings() {
  if (running_) return;
  SettingsResult settings;
  if (!ShowSettingsDialog(hwnd_, instance_, app_settings_, &settings)) return;
  app_settings_ = settings.settings;
  app_settings_.Save(SettingsPath());
  for (const ProviderSpec& provider : app_settings_.providers) {
    auto key = settings.keys.find(provider.id);
    std::string value = key == settings.keys.end() ? std::string() : Trim(key->second);
    if (!SaveProviderKey(provider.id, value)) {
      MessageBoxW(hwnd_, L"An API key could not be encrypted and saved for this Windows account.",
                  L"Feather", MB_OK | MB_ICONWARNING);
      break;
    }
  }
  for (const std::string& id : settings.removed_key_ids) ClearProviderKey(id);
  for (const std::string& id : ProviderKeyIds()) {
    if (!app_settings_.FindProvider(id)) ClearProviderKey(id);
  }
  show_reasoning_ = app_settings_.show_reasoning;
  chat_.SetShowReasoning(show_reasoning_);
  EnsureActiveWorkspace();
  RefreshSessions();
  ApplyGeneralSettingsToSession();
  ApplyCurrentModelToSession();
  RefreshModelCombo();
  if (session_.config.model.empty() && !model_choices_.empty() && !running_) ApplyModelChoice(0);
  RefreshEffortCombo();
  RebuildChatFromSession();
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
}

void MainWindow::ApplyCurrentModelToSession() {
  if (session_.id.empty() || session_.config.model.empty()) return;
  const ProviderSpec* provider = app_settings_.FindProvider(session_.config.provider_id);
  const ModelSpec* model = provider ? app_settings_.FindModel(provider->id, session_.config.model_id) : nullptr;
  if (!provider || !model) return;
  if (!session_.items.empty() && provider->protocol != session_.config.provider) return;
  ApplyProviderToConfig(*provider, *model, session_.config.reasoning_effort, &session_.config);
  session_.config.workspace_id = active_workspace_id_;
  session_.SaveConfig();
  if (agent_ && !running_) agent_->ApplyConfig(session_.config);
}

void MainWindow::ApplyGeneralSettingsToSession() {
  if (session_.id.empty()) return;
  session_.config.show_reasoning = app_settings_.show_reasoning;
  session_.config.stream = app_settings_.stream;
  session_.config.compaction_enabled = app_settings_.compaction_enabled;
  session_.config.cmd_timeout_s = app_settings_.cmd_timeout_s;
  session_.config.stream_idle_timeout_ms = app_settings_.stream_idle_timeout_ms;
  session_.SaveConfig();
  if (agent_ && !running_) agent_->ApplyConfig(session_.config);
}

void MainWindow::OpenWorkspaceFolder() {
  EnsureActiveWorkspace();
  std::wstring path = Utf8ToWide(ActiveWorkspacePath());
  if (path.empty()) path = Utf8ToWide(session_.config.workdir);
  if (path.empty() || !IsDirectory(path)) {
    MessageBoxW(hwnd_,
                L"There is no workspace folder to open. Add one in Settings → Workspaces, or use "
                L"File → Add or Switch Workspace.",
                L"Feather", MB_OK | MB_ICONINFORMATION);
    return;
  }
  RevealInExplorer(path);
}

void MainWindow::RevealDataFolder() { RevealInExplorer(FeatherHome()); }

void MainWindow::ShowAbout() {
  std::wstring text = Utf8ToWide(std::string("Feather ") + FEATHER_VERSION) + L"\n\n"
      L"A native Windows XP port of the FreeHand agent harness.\n"
      L"One shell, one editable transcript, one meter — no web frontend.\n\n"
      L"Inspired by Microsoft FreeHand (MIT). Not affiliated with Microsoft.\n\n"
      L"Data: " + FeatherHome();
  MessageBoxW(hwnd_, text.c_str(), L"About Feather", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::RebuildChatFromSession() {
  chat_.SetShowReasoning(show_reasoning_);
  std::vector<ChatEntry> entries = EntriesFromSession(session_);
  if (session_.config.model.empty()) {
    ChatEntry notice;
    notice.kind = ChatEntry::Kind::Notice;
    notice.text = L"No model is configured. Open Settings → Models to add a provider, a model and its reasoning "
                  L"levels. The model and reasoning menus beside the input will then become active.";
    entries.insert(entries.begin(), notice);
  }
  chat_.SetEntries(std::move(entries));
}

void MainWindow::UpdateHeader() {
  std::wstring title = Utf8ToWide(session_.title.empty() ? "New session" : session_.title);
  SetWindowTextW(title_label_, title.c_str());
  std::wstring path = Utf8ToWide(session_.config.workdir);
  if (path.empty()) path = L"(no workspace)";
  path += L"  ·  ";
  const ProviderSpec* provider = app_settings_.FindProvider(session_.config.provider_id);
  path += provider ? Utf8ToWide(provider->name)
                   : (session_.config.provider.empty() ? std::wstring(L"No provider")
                                                       : Utf8ToWide(ProtocolLabel(session_.config.provider)));
  path += L" / ";
  path += Utf8ToWide(session_.config.model.empty() ? "no model" : session_.config.model);
  SetWindowTextW(path_label_, path.c_str());
  std::wstring caption = L"Feather - " + title;
  SetWindowTextW(hwnd_, caption.c_str());
}

void MainWindow::UpdateStatusBar(const Meta& meta, double live_elapsed) {
  std::wstring state = running_ ? L"Working…" : (meta.status == "idle" ? L"Ready" : Utf8ToWide(meta.status));
  const ProviderSpec* provider = app_settings_.FindProvider(session_.config.provider_id);
  std::wstring first = state + L"  ·  " +
                       (provider ? Utf8ToWide(provider->name)
                                 : (session_.config.provider.empty() ? std::wstring(L"No provider")
                                                                     : Utf8ToWide(ProtocolLabel(session_.config.provider)))) +
                       L" / " + Utf8ToWide(session_.config.model.empty() ? "no model" : session_.config.model);
  std::wstring second = L"context " + Comma(meta.last_context_tokens);
  if (session_.config.context_window > 0) second += L" / " + Comma(session_.config.context_window);
  second += L" tokens  ·  turn " + std::to_wstring(meta.turn);
  std::wstring third = Utf8ToWide(FormatMoney(meta.cost_usd, meta.cost_known));
  std::wstring fourth = Utf8ToWide(FormatDuration(live_elapsed)) + L" elapsed";
  SendMessageW(status_bar_, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(first.c_str()));
  SendMessageW(status_bar_, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(second.c_str()));
  SendMessageW(status_bar_, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(third.c_str()));
  SendMessageW(status_bar_, SB_SETTEXTW, 3, reinterpret_cast<LPARAM>(fourth.c_str()));
}

void MainWindow::SetBusy(bool busy) {
  running_ = busy;
  EnableWindow(input_edit_, !busy);
  EnableWindow(send_button_, !busy && !session_.config.model.empty());
  EnableWindow(stop_button_, busy);
  EnableWindow(new_button_, !busy);
  EnableWindow(session_tree_, !busy);
  EnableWindow(folder_button_, !busy);
  EnableWindow(settings_button_, !busy);
  EnableWindow(model_combo_, !busy && !model_choices_.empty());
  EnableWindow(effort_combo_, !busy && !session_.config.model.empty());
  if (HMENU menu = GetMenu(hwnd_)) {
    EnableMenuItem(menu, ID_STOP, MF_BYCOMMAND | (busy ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, ID_NEW_SESSION, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, ID_OPEN_FOLDER, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(menu, ID_SETTINGS, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));
  }
  if (!busy) {
    SetFocus(input_edit_);
    UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
  }
}

void MainWindow::SetStatusText(const std::wstring& text) {
  const ProviderSpec* provider = app_settings_.FindProvider(session_.config.provider_id);
  std::wstring first = text + L"  ·  " +
                       (provider ? Utf8ToWide(provider->name)
                                 : (session_.config.provider.empty() ? std::wstring(L"No provider")
                                                                     : Utf8ToWide(ProtocolLabel(session_.config.provider)))) +
                       L" / " + Utf8ToWide(session_.config.model.empty() ? "no model" : session_.config.model);
  SendMessageW(status_bar_, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(first.c_str()));
}

std::wstring MainWindow::EditText() const {
  int length = GetWindowTextLengthW(input_edit_);
  std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
  if (length > 0) GetWindowTextW(input_edit_, &text[0], length + 1);
  text.resize(static_cast<std::size_t>(length));
  return text;
}

void MainWindow::ShowTurnResult(const std::string& status, const std::string& summary) {
  if (status == "replied") return;
  ChatEntry entry;
  if (status == "error" || status == "context_full" || status == "stopped_refusal") {
    entry.kind = ChatEntry::Kind::Error;
  } else {
    entry.kind = ChatEntry::Kind::Notice;
  }
  if (summary.empty()) {
    entry.text = Utf8ToWide("The turn ended: " + status);
  } else {
    entry.text = Utf8ToWide(summary);
  }
  chat_.AddEntry(entry);
}

void MainWindow::OnClose() {
  if (running_) {
    int answer = MessageBoxW(hwnd_, L"A turn is running. Stop it and quit?", L"Feather",
                             MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (answer != IDYES) return;
    if (agent_) {
      agent_->Stop();
      agent_->Wait();
    }
  }
  SaveUiState();
  DestroyWindow(hwnd_);
}

void MainWindow::OnDestroy() {
  closing_ = true;
  if (agent_) {
    agent_->Stop();
    agent_->Wait();
    agent_.reset();
  }
  PostQuitMessage(0);
}

void MainWindow::SaveUiState() {
  Json root = Json::Object();
  WINDOWPLACEMENT placement;
  std::memset(&placement, 0, sizeof(placement));
  placement.length = sizeof(placement);
  if (GetWindowPlacement(hwnd_, &placement)) {
    RECT bounds = placement.rcNormalPosition;
    Json rect = Json::Object();
    rect["left"] = static_cast<int64_t>(bounds.left);
    rect["top"] = static_cast<int64_t>(bounds.top);
    rect["right"] = static_cast<int64_t>(bounds.right);
    rect["bottom"] = static_cast<int64_t>(bounds.bottom);
    root["bounds"] = rect;
  }
  root["selected"] = selected_id_;
  root["show_reasoning"] = show_reasoning_;
  WriteFileAtomic(DataFilePath("ui.json"), root.dump(1) + "\n");
  app_settings_.show_reasoning = show_reasoning_;
  if (!active_workspace_id_.empty()) app_settings_.selected_workspace = active_workspace_id_;
  app_settings_.Save(SettingsPath());
}

void MainWindow::LoadUiState() {
  app_settings_ = AppSettings::Load(SettingsPath());
  app_settings_.EnsureDefaultWorkspace();
  active_workspace_id_ = app_settings_.selected_workspace;
  if (!app_settings_.FindWorkspace(active_workspace_id_) && !app_settings_.workspaces.empty()) {
    active_workspace_id_ = app_settings_.workspaces.front().id;
  }
  show_reasoning_ = app_settings_.show_reasoning;
  std::string raw;
  if (!ReadFile(DataFilePath("ui.json"), &raw)) return;
  Json root = Json::Parse(raw, nullptr);
  if (!root.is_object()) return;
  selected_id_ = root["selected"].as_string();
  show_reasoning_ = root["show_reasoning"].as_bool(show_reasoning_);
  app_settings_.show_reasoning = show_reasoning_;
  const Json& bounds = root["bounds"];
  if (bounds.is_object()) {
    long left = static_cast<long>(bounds["left"].as_int64(0));
    long top = static_cast<long>(bounds["top"].as_int64(0));
    long right = static_cast<long>(bounds["right"].as_int64(0));
    long bottom = static_cast<long>(bounds["bottom"].as_int64(0));
    if (right > left + 400 && bottom > top + 300) {
      startup_bounds_.left = left;
      startup_bounds_.top = top;
      startup_bounds_.right = right;
      startup_bounds_.bottom = bottom;
      has_startup_bounds_ = true;
    }
  }
}

void MainWindow::OnDelta(const std::string& kind, const std::string& text) {
  bool post = false;
  {
    CriticalLock lock(queue_mutex_);
    pending_deltas_.emplace_back(kind, text);
    if (!delta_posted_) {
      delta_posted_ = true;
      post = true;
    }
  }
  if (post && hwnd_) PostMessageW(hwnd_, kDeltaMessage, 0, 0);
}

void MainWindow::OnToolStart(const std::string& name, const std::string& description,
                             const std::string& command) {
  ToolStartPayload* payload = new ToolStartPayload{name, description, command};
  if (!PostMessageW(hwnd_, kToolStartMessage, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
}

void MainWindow::OnToolEnd(const std::string& name, int exit_code, const std::string& output) {
  ToolEndPayload* payload = new ToolEndPayload{name, exit_code, output};
  if (!PostMessageW(hwnd_, kToolEndMessage, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
}

void MainWindow::OnStatus(const Meta& meta, double live_elapsed_s) {
  StatusPayload* payload = new StatusPayload{meta, live_elapsed_s};
  if (!PostMessageW(hwnd_, kStatusMessage, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
}

void MainWindow::OnTurnEnd(const std::string& status, const std::string& summary) {
  TurnEndPayload* payload = new TurnEndPayload{status, summary};
  if (!PostMessageW(hwnd_, kTurnEndMessage, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
}

void MainWindow::OnDeltaNotify() {
  std::vector<std::pair<std::string, std::string>> deltas;
  {
    CriticalLock lock(queue_mutex_);
    deltas.swap(pending_deltas_);
    delta_posted_ = false;
  }
  for (const auto& delta : deltas) chat_.AppendDelta(delta.first, delta.second);
  SetStatusText(L"Receiving…");
}

void MainWindow::OnStatusNotify(LPARAM lparam) {
  StatusPayload* payload = reinterpret_cast<StatusPayload*>(lparam);
  if (!payload) return;
  UpdateStatusBar(payload->meta, payload->live_elapsed);
  delete payload;
}

void MainWindow::OnTurnEndNotify(LPARAM lparam) {
  TurnEndPayload* payload = reinterpret_cast<TurnEndPayload*>(lparam);
  std::string status = payload ? payload->status : "error";
  std::string summary = payload ? payload->summary : std::string();
  delete payload;

  if (agent_) agent_->Wait();
  running_ = false;
  if (agent_) agent_.reset();

  Session reloaded;
  if (!session_.id.empty() && reloaded.Load(session_.id)) {
    session_ = std::move(reloaded);
    agent_ = std::make_unique<Agent>(&session_, this);
    agent_->Start();
  } else {
    // Keep the in-memory session usable even if another process made the files unreadable.
    agent_ = std::make_unique<Agent>(&session_, this);
    agent_->Start();
  }
  RebuildChatFromSession();
  ShowTurnResult(status, summary);
  RefreshSessions();
  RefreshModelCombo();
  if (session_.config.model.empty() && !model_choices_.empty() && !running_) ApplyModelChoice(0);
  RefreshEffortCombo();
  SetBusy(false);
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
  SetFocus(input_edit_);
}

void MainWindow::OnToolStartNotify(LPARAM lparam) {
  ToolStartPayload* payload = reinterpret_cast<ToolStartPayload*>(lparam);
  if (!payload) return;
  chat_.FinalizeStreaming();
  ChatEntry entry;
  entry.kind = ChatEntry::Kind::Tool;
  entry.title = Utf8ToWide(payload->name);
  if (!payload->description.empty()) entry.title += L" · " + Utf8ToWide(payload->description);
  entry.text = Utf8ToWide(payload->command);
  chat_.AddEntry(entry);
  std::wstring status = L"Running " + Utf8ToWide(payload->description.empty() ? payload->name : payload->description);
  SetStatusText(status);
  delete payload;
}

void MainWindow::OnToolEndNotify(LPARAM lparam) {
  ToolEndPayload* payload = reinterpret_cast<ToolEndPayload*>(lparam);
  if (!payload) return;
  chat_.UpdateLastToolOutput(Utf8ToWide(payload->output));
  std::wstring status = L"Tool finished";
  if (payload->exit_code != 0) status += L" (exit " + std::to_wstring(payload->exit_code) + L")";
  SetStatusText(status);
  delete payload;
}

}  // namespace feather