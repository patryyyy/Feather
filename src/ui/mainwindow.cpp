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
  if (!selected_id_.empty() && PathExists(SessionDir(selected_id_))) {
    LoadSession(selected_id_);
  } else if (!sessions_.empty()) {
    LoadSession(sessions_.front().id);
  } else {
    NewSession();
  }
  chat_.SetShowReasoning(show_reasoning_);
  SetBusy(false);
}

void MainWindow::BuildMenu() {
  HMENU menu = CreateMenu();
  HMENU file = CreatePopupMenu();
  AppendMenuW(file, MF_STRING, ID_NEW_SESSION, L"&New Session\tCtrl+N");
  AppendMenuW(file, MF_STRING, ID_OPEN_FOLDER, L"Open &Folder…\tCtrl+O");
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
  sessions_label_ = CreateWindowExW(0, L"STATIC", L"SESSIONS", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_,
                                    nullptr, instance_, nullptr);
  new_button_ = CreateWindowExW(0, L"BUTTON", L"New session", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                                0, 0, 0, hwnd_, reinterpret_cast<HMENU>(ID_NEW_SESSION), instance_, nullptr);
  session_list_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
                                      LBS_NOINTEGRALHEIGHT,
                                  0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(IDC_SESSION_LIST), instance_, nullptr);
  footer_label_ = CreateWindowExW(0, L"STATIC",
                                  Utf8ToWide(std::string("Windows XP edition · v") + FEATHER_VERSION).c_str(),
                                  WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_, nullptr, instance_, nullptr);
  title_label_ = CreateWindowExW(0, L"STATIC", L"New session", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 0, 0,
                                 0, 0, hwnd_, nullptr, instance_, nullptr);
  path_label_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 0, 0, 0, 0,
                                hwnd_, nullptr, instance_, nullptr);
  folder_button_ = CreateWindowExW(0, L"BUTTON", L"Folder…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0,
                                   0, 0, hwnd_, reinterpret_cast<HMENU>(ID_OPEN_FOLDER), instance_, nullptr);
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
  SetWindowTheme(session_list_, L"Explorer", nullptr);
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
  SendMessageW(session_list_, WM_SETFONT, reinterpret_cast<WPARAM>(button), TRUE);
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
  SetWindowPos(session_list_, nullptr, theme::Scale(12), list_top, sidebar - theme::Scale(24),
               std::max(0, height - status_height - list_top - footer_height), SWP_NOZORDER | SWP_NOACTIVATE);
  RECT list_rect;
  GetClientRect(session_list_, &list_rect);
  int visible_items = std::max(1, static_cast<int>(list_rect.bottom - list_rect.top) / theme::Scale(52));
  ShowScrollBar(session_list_, SB_VERT, static_cast<int>(sessions_.size()) > visible_items);
  SetWindowPos(footer_label_, nullptr, pad, height - status_height - footer_height + theme::Scale(6),
               sidebar - pad * 2, theme::Scale(18), SWP_NOZORDER | SWP_NOACTIVATE);

  int main_x = sidebar;
  int header_height = theme::Scale(64);
  int settings_width = theme::Scale(76);
  int folder_width = theme::Scale(76);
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

  int composer_height = theme::Scale(112);
  int chat_height = std::max(0, height - status_height - header_height - composer_height);
  SetWindowPos(chat_view_, nullptr, main_x, header_height, width - main_x, chat_height,
               SWP_NOZORDER | SWP_NOACTIVATE);
  int send_width = theme::Scale(86);
  int stop_width = theme::Scale(70);
  int edit_x = main_x + theme::Scale(24);
  int edit_y = header_height + chat_height + theme::Scale(10);
  int edit_width = std::max(0, width - edit_x - theme::Scale(24) - send_width - stop_width - button_gap * 2);
  SetWindowPos(input_edit_, nullptr, edit_x, edit_y, edit_width, theme::Scale(66),
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(stop_button_, nullptr, edit_x + edit_width + button_gap, edit_y + theme::Scale(34), stop_width,
               theme::Scale(30), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(send_button_, nullptr, edit_x + edit_width + button_gap + stop_width + button_gap,
               edit_y + theme::Scale(34), send_width, theme::Scale(30), SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(hint_label_, nullptr, edit_x, edit_y + theme::Scale(68), edit_width, theme::Scale(16),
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
  int composer_top = height - status_height - theme::Scale(112);
  RECT composer = {sidebar, composer_top, width, composer_top + 1};
  FillRect(dc, &composer, theme::Brush(theme::Border()));
  EndPaint(hwnd_, &paint);
}

void MainWindow::OnCommand(WPARAM wparam, LPARAM lparam) {
  (void)lparam;
  int id = LOWORD(wparam);
  if (id == IDC_SESSION_LIST && HIWORD(wparam) == LBN_SELCHANGE) {
    if (running_) return;
    int index = static_cast<int>(SendMessageW(session_list_, LB_GETCURSEL, 0, 0));
    if (index >= 0 && index < static_cast<int>(sessions_.size())) {
      const std::string next_id = sessions_[static_cast<std::size_t>(index)].id;
      if (next_id != selected_id_) LoadSession(next_id);
    }
    return;
  }
  switch (id) {
    case ID_NEW_SESSION: NewSession(); break;
    case ID_OPEN_FOLDER: OpenFolder(); break;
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
      if (!sessions_.empty()) LoadSession(sessions_.front().id);
      else NewSession();
      break;
    }
    case ID_SHOW_REASONING_MENU:
      show_reasoning_ = !show_reasoning_;
      global_config_.show_reasoning = show_reasoning_;
      global_config_.Save(ConfigPath());
      chat_.SetShowReasoning(show_reasoning_);
      break;
    default: break;
  }
}

void MainWindow::OnNotify(LPARAM lparam) {
  (void)lparam;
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
  SendMessageW(session_list_, LB_RESETCONTENT, 0, 0);
  for (const SessionInfo& session : sessions_) {
    std::wstring title = Utf8ToWide(session.title.empty() ? "New session" : session.title);
    SendMessageW(session_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
  }
  RECT list_rect;
  GetClientRect(session_list_, &list_rect);
  int visible_items = std::max(1, static_cast<int>(list_rect.bottom - list_rect.top) / theme::Scale(52));
  ShowScrollBar(session_list_, SB_VERT, static_cast<int>(sessions_.size()) > visible_items);
  SelectSessionInList(selected_id_);
}

void MainWindow::SelectSessionInList(const std::string& id) {
  for (std::size_t i = 0; i < sessions_.size(); ++i) {
    if (sessions_[i].id == id) {
      SendMessageW(session_list_, LB_SETCURSEL, i, 0);
      return;
    }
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
  if (!session_.config.workdir.empty()) global_config_.workdir = session_.config.workdir;
  agent_ = std::make_unique<Agent>(&session_, this);
  agent_->Start();
  running_ = false;
  SetBusy(false);
  SelectSessionInList(selected_id_);
  RebuildChatFromSession();
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
  SetFocus(input_edit_);
}

void MainWindow::NewSession() {
  if (running_) return;
  Session next;
  Config cfg = global_config_;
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
  agent_ = std::make_unique<Agent>(&session_, this);
  agent_->Start();
  running_ = false;
  SetBusy(false);
  RefreshSessions();
  RebuildChatFromSession();
  UpdateHeader();
  UpdateStatusBar(session_.meta, session_.meta.elapsed_s);
  SetFocus(input_edit_);
}

void MainWindow::SendMessageText() {
  if (running_ || !agent_) return;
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
  browse.lpszTitle = L"Choose the folder Feather works in";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
  PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
  if (!item) return;
  wchar_t path[MAX_PATH];
  std::wstring folder;
  if (SHGetPathFromIDListW(item, path)) folder = path;
  CoTaskMemFree(item);
  if (folder.empty()) return;
  global_config_.workdir = WideToUtf8(folder);
  global_config_.Save(ConfigPath());
  if (agent_ && !running_) {
    session_.config.workdir = global_config_.workdir;
    session_.SaveConfig();
    agent_->ApplyConfig(session_.config);
  }
  UpdateHeader();
}

void MainWindow::OpenSettings() {
  if (running_) return;
  SettingsResult settings;
  settings.config = session_.id.empty() ? global_config_ : session_.config;
  if (!ShowSettingsDialog(hwnd_, &settings)) return;
  if (settings.clear_key) {
    ClearApiKey();
  } else {
    std::string key = Trim(settings.new_key);
    if (!key.empty() && !SaveApiKey(key)) {
      MessageBoxW(hwnd_, L"The API key could not be encrypted and saved for this Windows account.",
                  L"Feather", MB_OK | MB_ICONWARNING);
    }
  }
  bool provider_changed = !session_.id.empty() && settings.config.provider != session_.config.provider;
  global_config_ = settings.config;
  global_config_.Save(ConfigPath());
  show_reasoning_ = settings.config.show_reasoning;
  chat_.SetShowReasoning(show_reasoning_);
  if (provider_changed && !session_.items.empty()) {
    int answer = MessageBoxW(hwnd_,
                             L"Changing the provider in a conversation that already has messages would need the "
                             L"transcript converted to another API format. Feather starts a new session instead.\n\n"
                             L"Create the new session now?",
                             L"Feather", MB_YESNO | MB_ICONQUESTION);
    if (answer == IDYES) NewSession();
    else UpdateHeader();
    return;
  }
  if (agent_ && !running_) {
    session_.config = settings.config;
    session_.SaveConfig();
    agent_->ApplyConfig(session_.config);
  }
  UpdateHeader();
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
  chat_.SetEntries(EntriesFromSession(session_));
}

void MainWindow::UpdateHeader() {
  std::wstring title = Utf8ToWide(session_.title.empty() ? "New session" : session_.title);
  SetWindowTextW(title_label_, title.c_str());
  std::wstring path = Utf8ToWide(session_.config.workdir);
  if (path.empty()) path = L"(no folder)";
  path += L"  ·  ";
  path += ProviderLabel(session_.config.provider);
  path += L" / ";
  path += Utf8ToWide(session_.config.model);
  SetWindowTextW(path_label_, path.c_str());
  std::wstring caption = L"Feather - " + title;
  SetWindowTextW(hwnd_, caption.c_str());
}

void MainWindow::UpdateStatusBar(const Meta& meta, double live_elapsed) {
  std::wstring state = running_ ? L"Working…" : (meta.status == "idle" ? L"Ready" : Utf8ToWide(meta.status));
  std::wstring first = state + L"  ·  " + ProviderLabel(session_.config.provider) + L" / " +
                       Utf8ToWide(session_.config.model);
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
  EnableWindow(send_button_, !busy);
  EnableWindow(stop_button_, busy);
  EnableWindow(new_button_, !busy);
  EnableWindow(session_list_, !busy);
  EnableWindow(folder_button_, !busy);
  EnableWindow(settings_button_, !busy);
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
  std::wstring first = text + L"  ·  " + ProviderLabel(session_.config.provider) + L" / " +
                       Utf8ToWide(session_.config.model);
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
  global_config_.show_reasoning = show_reasoning_;
  global_config_.Save(ConfigPath());
}

void MainWindow::LoadUiState() {
  global_config_ = Config::Load(ConfigPath());
  show_reasoning_ = global_config_.show_reasoning;
  std::string raw;
  if (!ReadFile(DataFilePath("ui.json"), &raw)) return;
  Json root = Json::Parse(raw, nullptr);
  if (!root.is_object()) return;
  selected_id_ = root["selected"].as_string();
  show_reasoning_ = root["show_reasoning"].as_bool(show_reasoning_);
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
  SetBusy(false);
  RefreshSessions();
  SelectSessionInList(selected_id_);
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