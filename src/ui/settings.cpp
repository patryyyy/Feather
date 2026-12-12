#include "ui/settings.h"

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <uxtheme.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "common/util.h"
#include "core/paths.h"
#include "ui/resource.h"
#include "ui/theme.h"

namespace feather {
namespace {

const wchar_t* kSettingsClass = L"FeatherSettingsWindow";

enum ControlId {
  ID_NAV = 3000,
  ID_GENERAL_SHOW = 3010,
  ID_GENERAL_STREAM = 3011,
  ID_GENERAL_COMPACT = 3012,
  ID_GENERAL_TIMEOUT = 3013,
  ID_GENERAL_DATA = 3014,
  ID_PROVIDER_LIST = 3100,
  ID_PROVIDER_ADD = 3101,
  ID_PROVIDER_REMOVE = 3102,
  ID_PROVIDER_NAME = 3110,
  ID_PROVIDER_PROTOCOL = 3111,
  ID_PROVIDER_BASE = 3112,
  ID_PROVIDER_KEY = 3113,
  ID_PROVIDER_KEY_CLEAR = 3114,
  ID_PROVIDER_KEY_ENV = 3115,
  ID_MODEL_LIST = 3200,
  ID_MODEL_ADD = 3201,
  ID_MODEL_REMOVE = 3202,
  ID_MODEL_NAME = 3210,
  ID_MODEL_CONTEXT = 3211,
  ID_MODEL_LEVELS = 3212,
  ID_WORKSPACE_LIST = 3300,
  ID_WORKSPACE_ADD = 3301,
  ID_WORKSPACE_REMOVE = 3302
};

std::wstring ReadText(HWND parent, int id) {
  HWND control = GetDlgItem(parent, id);
  if (!control) return std::wstring();
  int length = GetWindowTextLengthW(control);
  std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
  if (length > 0) GetWindowTextW(control, &text[0], length + 1);
  text.resize(static_cast<std::size_t>(length));
  return text;
}

std::string ReadUtf8(HWND parent, int id) { return WideToUtf8(ReadText(parent, id)); }

void SetTextUtf8(HWND parent, int id, const std::string& text) {
  SetDlgItemTextW(parent, id, Utf8ToWide(text).c_str());
}

std::vector<std::string> SplitLevels(const std::string& text) {
  std::vector<std::string> levels;
  std::string current;
  for (char c : text) {
    if (c == ',' || c == ';' || c == '\n') {
      std::string level = Trim(current);
      if (!level.empty()) levels.push_back(level);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  std::string level = Trim(current);
  if (!level.empty()) levels.push_back(level);
  return levels.empty() ? DefaultReasoningLevels() : levels;
}

std::string JoinLevels(const std::vector<std::string>& levels) {
  std::string out;
  for (const std::string& level : levels) {
    if (!out.empty()) out += ", ";
    out += level;
  }
  return out;
}

int ClampInt(const std::string& text, int fallback, int low, int high) {
  if (text.empty()) return fallback;
  char* end = nullptr;
  long value = std::strtol(text.c_str(), &end, 10);
  if (!end || *end != '\0') return fallback;
  if (value < low) value = low;
  if (value > high) value = high;
  return static_cast<int>(value);
}

std::wstring BrowseFolder(HWND owner) {
  BROWSEINFOW browse;
  std::memset(&browse, 0, sizeof(browse));
  browse.hwndOwner = owner;
  browse.lpszTitle = L"Choose a workspace folder";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
  PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
  if (!item) return std::wstring();
  wchar_t path[MAX_PATH];
  std::wstring result;
  if (SHGetPathFromIDListW(item, path)) result = path;
  CoTaskMemFree(item);
  return result;
}

class SettingsWindow {
 public:
  SettingsWindow(HWND parent, HINSTANCE instance, const AppSettings& current, SettingsResult* result)
      : parent_(parent), instance_(instance), working_(current), result_(result) {}

  bool Create() {
    WNDCLASSEXW wc;
    std::memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &SettingsWindow::WndProc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kSettingsClass;
    RegisterClassExW(&wc);

    int width = theme::Scale(840);
    int height = theme::Scale(600);
    RECT parent_rect;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    if (parent_ && GetWindowRect(parent_, &parent_rect)) {
      x = parent_rect.left + ((parent_rect.right - parent_rect.left) - width) / 2;
      y = parent_rect.top + ((parent_rect.bottom - parent_rect.top) - height) / 2;
    }
    hwnd_ = CreateWindowExW(WS_EX_DLGMODALFRAME, kSettingsClass, L"Feather Settings",
                            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, y, width, height, parent_,
                            nullptr, instance_, this);
    if (!hwnd_) return false;

    for (ProviderSpec& provider : working_.providers) {
      std::string key;
      if (LoadProviderKey(provider.id, &key)) keys_[provider.id] = key;
    }
    original_keys_ = keys_;
    CreateControls();
    RefreshProviderList();
    RefreshWorkspaceList();
    ShowPage(0);
    return true;
  }

  int Run() {
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    EnableWindow(parent_, FALSE);
    SetFocus(nav_);
    MSG message;
    while (!done_ && GetMessageW(&message, nullptr, 0, 0) > 0) {
      if (!IsDialogMessageW(hwnd_, &message)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
    }
    EnableWindow(parent_, TRUE);
    SetActiveWindow(parent_);
    return accepted_ ? IDOK : IDCANCEL;
  }

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
      CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
      SettingsWindow* window = reinterpret_cast<SettingsWindow*>(create->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
      window->hwnd_ = hwnd;
    }
    SettingsWindow* window = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!window) return DefWindowProcW(hwnd, message, wparam, lparam);
    return window->Handle(message, wparam, lparam);
  }

  LRESULT Handle(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
      case WM_CREATE:
        return 0;
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
        Paint();
        return 0;
      case WM_CTLCOLORSTATIC:
      case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, theme::Text());
        SetBkColor(dc, theme::Bg());
        return reinterpret_cast<LRESULT>(theme::Brush(theme::Bg()));
      }
      case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, theme::Text());
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(theme::Brush(RGB(255, 255, 255)));
      }
      case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, theme::Text());
        SetBkColor(dc, theme::Bg());
        return reinterpret_cast<LRESULT>(theme::Brush(theme::Bg()));
      }
      case WM_COMMAND:
        OnCommand(wparam, lparam);
        return 0;
      case WM_CLOSE:
        Cancel();
        return 0;
      case WM_DESTROY:
        hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
  }

  void Paint() {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(hwnd_, &paint);
    RECT rc;
    GetClientRect(hwnd_, &rc);
    FillRect(dc, &rc, theme::Brush(theme::Bg()));
    RECT side = {0, 0, theme::Scale(166), rc.bottom};
    FillRect(dc, &side, theme::Brush(theme::Sidebar()));
    RECT divider = {theme::Scale(166), 0, theme::Scale(166) + 1, rc.bottom};
    FillRect(dc, &divider, theme::Brush(theme::Border()));
    RECT bottom = {0, rc.bottom - theme::Scale(46), rc.right, rc.bottom - theme::Scale(45)};
    FillRect(dc, &bottom, theme::Brush(theme::Border()));
    EndPaint(hwnd_, &paint);
  }

  void CreateControls() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int nav_width = theme::Scale(150);
    int page_x = theme::Scale(180);
    int page_y = theme::Scale(16);
    int page_w = rc.right - page_x - theme::Scale(16);
    int page_h = rc.bottom - theme::Scale(70);

    nav_ = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY, 8,
                           theme::Scale(14), nav_width, page_h, hwnd_, reinterpret_cast<HMENU>(ID_NAV), instance_,
                           nullptr);
    AddString(nav_, L"General");
    AddString(nav_, L"Models");
    AddString(nav_, L"Workspaces");
    SendMessageW(nav_, LB_SETCURSEL, 0, 0);
    SetWindowTheme(nav_, L"Explorer", nullptr);

    HFONT body = theme::UiFont(12);
    HFONT small_font = theme::UiFont(9);
    HFONT header = theme::UiFont(14, true);

    auto text = [&](int page, const wchar_t* value, int x, int y, int w, int h, HFONT font) {
      HWND control = CreateWindowExW(0, L"STATIC", value, WS_CHILD | SS_LEFT, page_x + theme::Scale(x),
                                     page_y + theme::Scale(y), theme::Scale(w), theme::Scale(h), hwnd_, nullptr,
                                     instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
      page_controls_[page].push_back(control);
      return control;
    };
    auto edit = [&](int page, int id, int x, int y, int w, int h) {
      HWND control = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                     page_x + theme::Scale(x), page_y + theme::Scale(y), theme::Scale(w),
                                     theme::Scale(h), hwnd_, reinterpret_cast<HMENU>(id), instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
      page_controls_[page].push_back(control);
      return control;
    };
    auto password = [&](int page, int id, int x, int y, int w, int h) {
      HWND control = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                     WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
                                     page_x + theme::Scale(x), page_y + theme::Scale(y), theme::Scale(w),
                                     theme::Scale(h), hwnd_, reinterpret_cast<HMENU>(id), instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
      SendMessageW(control, EM_SETLIMITTEXT, 4096, 0);
      page_controls_[page].push_back(control);
      return control;
    };
    auto button = [&](int page, int id, const wchar_t* label, int x, int y, int w, int h) {
      HWND control = CreateWindowExW(0, L"BUTTON", label, WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                     page_x + theme::Scale(x), page_y + theme::Scale(y), theme::Scale(w),
                                     theme::Scale(h), hwnd_, reinterpret_cast<HMENU>(id), instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
      page_controls_[page].push_back(control);
      return control;
    };
    auto check = [&](int page, int id, const wchar_t* label, int x, int y, int w) {
      HWND control = CreateWindowExW(0, L"BUTTON", label, WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     page_x + theme::Scale(x), page_y + theme::Scale(y), theme::Scale(w),
                                     theme::Scale(18), hwnd_, reinterpret_cast<HMENU>(id), instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
      page_controls_[page].push_back(control);
      return control;
    };
    auto list = [&](int page, int id, int x, int y, int w, int h) {
      HWND control = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                     WS_CHILD | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                                     page_x + theme::Scale(x), page_y + theme::Scale(y), theme::Scale(w),
                                     theme::Scale(h), hwnd_, reinterpret_cast<HMENU>(id), instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
      SetWindowTheme(control, L"Explorer", nullptr);
      page_controls_[page].push_back(control);
      return control;
    };
    auto combo = [&](int page, int id, int x, int y, int w) {
      HWND control = CreateWindowExW(0, L"COMBOBOX", L"",
                                     WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                                     page_x + theme::Scale(x), page_y + theme::Scale(y), theme::Scale(w),
                                     theme::Scale(120), hwnd_, reinterpret_cast<HMENU>(id), instance_, nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
      page_controls_[page].push_back(control);
      return control;
    };

    // General
    page_controls_[0].clear();
    text(0, L"General", 0, 0, 300, 24, header);
    check(0, ID_GENERAL_SHOW, L"Show reasoning and thinking blocks", 0, 42, 280);
    check(0, ID_GENERAL_STREAM, L"Stream model responses", 0, 70, 280);
    check(0, ID_GENERAL_COMPACT, L"Automatic compaction near the context limit", 0, 98, 340);
    text(0, L"Command timeout (seconds)", 0, 138, 180, 18, small_font);
    edit(0, ID_GENERAL_TIMEOUT, 185, 134, 70, 22);
    text(0, L"Context and cost stay in the session transcript; they are not a provider bill.", 0, 174, 440,
         18, small_font);
    button(0, ID_GENERAL_DATA, L"Open data folder", 0, 208, 140, 28);

    // Models
    page_controls_[1].clear();
    text(1, L"Providers and models", 0, 0, 400, 24, header);
    text(1, L"Providers", 0, 26, 120, 18, small_font);
    list(1, ID_PROVIDER_LIST, 0, 44, 180, 180);
    button(1, ID_PROVIDER_ADD, L"Add provider", 0, 230, 100, 28);
    button(1, ID_PROVIDER_REMOVE, L"Remove", 106, 230, 74, 28);

    text(1, L"Name", 200, 26, 60, 18, small_font);
    edit(1, ID_PROVIDER_NAME, 200, 42, 180, 22);
    text(1, L"API protocol", 390, 26, 100, 18, small_font);
    HWND protocol_combo = combo(1, ID_PROVIDER_PROTOCOL, 390, 42, 180);
    AddComboString(protocol_combo, L"OpenAI Chat Completions");
    AddComboString(protocol_combo, L"OpenAI Responses");
    AddComboString(protocol_combo, L"Anthropic Messages");
    SendMessageW(protocol_combo, CB_SETCURSEL, 0, 0);
    text(1, L"Base URL", 200, 72, 70, 18, small_font);
    edit(1, ID_PROVIDER_BASE, 200, 88, page_w - 220, 22);
    text(1, L"API key", 200, 118, 70, 18, small_font);
    password(1, ID_PROVIDER_KEY, 200, 134, 260, 22);
    button(1, ID_PROVIDER_KEY_CLEAR, L"Clear", 468, 133, 50, 24);
    text(1, L"Key env (optional)", 200, 164, 110, 18, small_font);
    edit(1, ID_PROVIDER_KEY_ENV, 312, 160, 160, 22);

    text(1, L"Models", 0, 270, 150, 24, header);
    list(1, ID_MODEL_LIST, 0, 294, 180, 126);
    button(1, ID_MODEL_ADD, L"Add model", 0, 426, 100, 28);
    button(1, ID_MODEL_REMOVE, L"Remove", 106, 426, 74, 28);

    text(1, L"Model name", 200, 294, 100, 18, small_font);
    edit(1, ID_MODEL_NAME, 200, 310, 180, 22);
    text(1, L"Context window", 390, 294, 100, 18, small_font);
    edit(1, ID_MODEL_CONTEXT, 390, 310, 100, 22);
    text(1, L"Reasoning levels", 200, 342, 110, 18, small_font);
    edit(1, ID_MODEL_LEVELS, 200, 358, page_w - 220, 22);
    text(1, L"Comma or semicolon separated, for example: off, low, high, max", 200, 386, 400, 18, small_font);
    text(1, L"The context window is shown in the meter. Reasoning levels become the effort menu in the composer.",
         200, 408, page_w - 220, 36, small_font);

    // Workspaces
    page_controls_[2].clear();
    text(2, L"Workspaces", 0, 0, 400, 24, header);
    text(2, L"Each workspace groups its sessions and is the shell's working folder.", 0, 26, 460, 18, small_font);
    list(2, ID_WORKSPACE_LIST, 0, 52, page_w, 300);
    button(2, ID_WORKSPACE_ADD, L"Add workspace…", 0, 358, 130, 28);
    button(2, ID_WORKSPACE_REMOVE, L"Remove", 138, 358, 80, 28);
    text(2, L"Removing a workspace does not delete its files or sessions. The left sidebar groups any session that "
            L"no longer has a workspace under Other.",
         0, 402, 480, 42, small_font);
    text(2, L"An API key is encrypted with DPAPI for this Windows account and is never written to settings.json.",
         0, 448, 520, 36, small_font);

    // Bottom buttons
    int bottom_y = rc.bottom - theme::Scale(34);
    HWND ok = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              rc.right - theme::Scale(16 + 76 + 8 + 76), bottom_y, theme::Scale(76),
                              theme::Scale(26), hwnd_, reinterpret_cast<HMENU>(IDOK), instance_, nullptr);
    HWND cancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  rc.right - theme::Scale(16 + 76), bottom_y, theme::Scale(76), theme::Scale(26),
                                  hwnd_, reinterpret_cast<HMENU>(IDCANCEL), instance_, nullptr);
    SendMessageW(ok, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
    SendMessageW(cancel, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
    SendMessageW(nav_, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
    SendMessageW(hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(body), TRUE);
  }

  static void AddString(HWND list, const std::wstring& text) {
    SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
  }

  static void AddComboString(HWND combo, const wchar_t* text) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
  }

  void AddControl(int page, HWND control) { page_controls_[page].push_back(control); }

  void ShowPage(int page) {
    page_ = page;
    for (int i = 0; i < 3; ++i) {
      for (HWND control : page_controls_[i]) ShowWindow(control, i == page ? SW_SHOW : SW_HIDE);
    }
    if (page == 0) LoadGeneral();
    if (page == 1) {
      RefreshProviderList();
      RefreshModelList();
    }
    if (page == 2) RefreshWorkspaceList();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  void LoadGeneral() {
    loading_ = true;
    CheckDlgButton(hwnd_, ID_GENERAL_SHOW, working_.show_reasoning ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, ID_GENERAL_STREAM, working_.stream ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, ID_GENERAL_COMPACT, working_.compaction_enabled ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(hwnd_, ID_GENERAL_TIMEOUT, std::to_wstring(working_.bash_timeout_s).c_str());
    loading_ = false;
  }

  void CommitGeneral() {
    if (loading_) return;
    working_.show_reasoning = IsDlgButtonChecked(hwnd_, ID_GENERAL_SHOW) == BST_CHECKED;
    working_.stream = IsDlgButtonChecked(hwnd_, ID_GENERAL_STREAM) == BST_CHECKED;
    working_.compaction_enabled = IsDlgButtonChecked(hwnd_, ID_GENERAL_COMPACT) == BST_CHECKED;
    working_.bash_timeout_s =
        ClampInt(ReadUtf8(hwnd_, ID_GENERAL_TIMEOUT), working_.bash_timeout_s, 1, 86400);
  }

  void RefreshProviderList() {
    HWND list = GetDlgItem(hwnd_, ID_PROVIDER_LIST);
    std::string keep;
    if (provider_index_ >= 0 && provider_index_ < static_cast<int>(working_.providers.size())) {
      keep = working_.providers[static_cast<std::size_t>(provider_index_)].id;
    }
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (std::size_t i = 0; i < working_.providers.size(); ++i) {
      const ProviderSpec& provider = working_.providers[i];
      std::wstring label = Utf8ToWide(provider.name);
      if (!provider.models.empty()) {
        label += L"  (" + std::to_wstring(provider.models.size()) + L" models)";
      }
      AddString(list, label);
      SendMessageW(list, LB_SETITEMDATA, i, static_cast<LPARAM>(i));
    }
    provider_index_ = -1;
    if (!keep.empty()) {
      for (std::size_t i = 0; i < working_.providers.size(); ++i) {
        if (working_.providers[i].id == keep) provider_index_ = static_cast<int>(i);
      }
    }
    if (provider_index_ < 0 && !working_.providers.empty()) provider_index_ = 0;
    if (provider_index_ >= 0) {
      SendMessageW(list, LB_SETCURSEL, provider_index_, 0);
      LoadProviderEditor(provider_index_);
    } else {
      ClearProviderEditor();
    }
    RefreshModelList();
  }

  void ClearProviderEditor() {
    loading_ = true;
    SetDlgItemTextW(hwnd_, ID_PROVIDER_NAME, L"");
    SetDlgItemTextW(hwnd_, ID_PROVIDER_BASE, L"");
    SetDlgItemTextW(hwnd_, ID_PROVIDER_KEY, L"");
    SetDlgItemTextW(hwnd_, ID_PROVIDER_KEY_ENV, L"");
    SendMessageW(GetDlgItem(hwnd_, ID_PROVIDER_PROTOCOL), CB_SETCURSEL, 0, 0);
    loading_ = false;
  }

  void LoadProviderEditor(int index) {
    if (index < 0 || index >= static_cast<int>(working_.providers.size())) return;
    loading_ = true;
    const ProviderSpec& provider = working_.providers[static_cast<std::size_t>(index)];
    SetDlgItemTextW(hwnd_, ID_PROVIDER_NAME, Utf8ToWide(provider.name).c_str());
    SetDlgItemTextW(hwnd_, ID_PROVIDER_BASE, Utf8ToWide(provider.base_url).c_str());
    SetDlgItemTextW(hwnd_, ID_PROVIDER_KEY_ENV, Utf8ToWide(provider.api_key_env).c_str());
    auto key = keys_.find(provider.id);
    SetDlgItemTextW(hwnd_, ID_PROVIDER_KEY, key == keys_.end() ? L"" : Utf8ToWide(key->second).c_str());
    HWND protocol = GetDlgItem(hwnd_, ID_PROVIDER_PROTOCOL);
    int selected = 0;
    if (provider.protocol == "openai-responses") selected = 1;
    if (provider.protocol == "anthropic") selected = 2;
    SendMessageW(protocol, CB_SETCURSEL, selected, 0);
    loading_ = false;
    RefreshModelList();
  }

  void CommitProviderEditor() {
    if (loading_ || provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) return;
    ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
    provider.name = ReadUtf8(hwnd_, ID_PROVIDER_NAME);
    if (provider.name.empty()) provider.name = "Provider";
    provider.base_url = ReadUtf8(hwnd_, ID_PROVIDER_BASE);
    provider.api_key_env = ReadUtf8(hwnd_, ID_PROVIDER_KEY_ENV);
    int protocol = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_PROVIDER_PROTOCOL), CB_GETCURSEL, 0, 0));
    if (protocol >= 0) {
      provider.protocol = protocol == 1 ? "openai-responses" : (protocol == 2 ? "anthropic" : "openai-chat");
    }
    std::string key = ReadUtf8(hwnd_, ID_PROVIDER_KEY);
    if (key.empty()) {
      keys_.erase(provider.id);
    } else {
      keys_[provider.id] = key;
    }
  }

  void RefreshModelList() {
    HWND list = GetDlgItem(hwnd_, ID_MODEL_LIST);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    if (provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) {
      model_index_ = -1;
      ClearModelEditor();
      return;
    }
    const ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
    for (std::size_t i = 0; i < provider.models.size(); ++i) {
      const ModelSpec& model = provider.models[i];
      std::wstring label = Utf8ToWide(model.name);
      if (model.context_window > 0) label += L"  (" + std::to_wstring(model.context_window) + L")";
      AddString(list, label);
      SendMessageW(list, LB_SETITEMDATA, i, static_cast<LPARAM>(i));
    }
    if (model_index_ < 0 || model_index_ >= static_cast<int>(provider.models.size())) model_index_ = 0;
    if (!provider.models.empty()) {
      SendMessageW(list, LB_SETCURSEL, model_index_, 0);
      LoadModelEditor(model_index_);
    } else {
      model_index_ = -1;
      ClearModelEditor();
    }
  }

  void ClearModelEditor() {
    loading_ = true;
    SetDlgItemTextW(hwnd_, ID_MODEL_NAME, L"");
    SetDlgItemTextW(hwnd_, ID_MODEL_CONTEXT, L"");
    SetDlgItemTextW(hwnd_, ID_MODEL_LEVELS, L"");
    loading_ = false;
  }

  void LoadModelEditor(int index) {
    if (provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) return;
    ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
    if (index < 0 || index >= static_cast<int>(provider.models.size())) return;
    loading_ = true;
    const ModelSpec& model = provider.models[static_cast<std::size_t>(index)];
    SetDlgItemTextW(hwnd_, ID_MODEL_NAME, Utf8ToWide(model.name).c_str());
    SetDlgItemTextW(hwnd_, ID_MODEL_CONTEXT, std::to_wstring(model.context_window).c_str());
    SetDlgItemTextW(hwnd_, ID_MODEL_LEVELS, Utf8ToWide(JoinLevels(model.reasoning_levels)).c_str());
    loading_ = false;
  }

  void CommitModelEditor() {
    if (loading_ || provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) return;
    ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
    if (model_index_ < 0 || model_index_ >= static_cast<int>(provider.models.size())) return;
    ModelSpec& model = provider.models[static_cast<std::size_t>(model_index_)];
    model.name = ReadUtf8(hwnd_, ID_MODEL_NAME);
    if (model.name.empty()) model.name = "model";
    model.context_window = ClampInt(ReadUtf8(hwnd_, ID_MODEL_CONTEXT), static_cast<int>(model.context_window), 1,
                                    100000000);
    model.reasoning_levels = SplitLevels(ReadUtf8(hwnd_, ID_MODEL_LEVELS));
  }

  void RefreshWorkspaceList() {
    HWND list = GetDlgItem(hwnd_, ID_WORKSPACE_LIST);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int extent = 0;
    for (std::size_t i = 0; i < working_.workspaces.size(); ++i) {
      const WorkspaceSpec& workspace = working_.workspaces[i];
      std::wstring label = Utf8ToWide(workspace.name) + L"  —  " + Utf8ToWide(workspace.path);
      AddString(list, label);
      SendMessageW(list, LB_SETITEMDATA, i, static_cast<LPARAM>(i));
      extent = std::max<int>(extent, static_cast<int>(label.size()) * theme::Scale(7));
    }
    SendMessageW(list, LB_SETHORIZONTALEXTENT, extent + theme::Scale(20), 0);
    if (workspace_index_ < 0 || workspace_index_ >= static_cast<int>(working_.workspaces.size())) {
      workspace_index_ = working_.workspaces.empty() ? -1 : 0;
    }
    if (workspace_index_ >= 0) SendMessageW(list, LB_SETCURSEL, workspace_index_, 0);
  }

  void OnCommand(WPARAM wparam, LPARAM lparam) {
    (void)lparam;
    int id = LOWORD(wparam);
    int code = HIWORD(wparam);
    if (id == IDOK) {
      if (SaveAll()) {
        accepted_ = true;
        done_ = true;
        DestroyWindow(hwnd_);
      }
      return;
    }
    if (id == IDCANCEL) {
      Cancel();
      return;
    }
    if (id == ID_NAV && code == LBN_SELCHANGE) {
      CommitAll();
      int page = static_cast<int>(SendMessageW(nav_, LB_GETCURSEL, 0, 0));
      if (page >= 0 && page < 3) ShowPage(page);
      return;
    }
    if (id == ID_PROVIDER_LIST && code == LBN_SELCHANGE) {
      CommitProviderEditor();
      CommitModelEditor();
      int index = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_PROVIDER_LIST), LB_GETCURSEL, 0, 0));
      if (index >= 0) {
        provider_index_ = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_PROVIDER_LIST), LB_GETITEMDATA,
                                                        index, 0));
        model_index_ = -1;
        LoadProviderEditor(provider_index_);
      }
      return;
    }
    if (id == ID_MODEL_LIST && code == LBN_SELCHANGE) {
      CommitModelEditor();
      int index = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_MODEL_LIST), LB_GETCURSEL, 0, 0));
      if (index >= 0) {
        model_index_ = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_MODEL_LIST), LB_GETITEMDATA, index, 0));
        LoadModelEditor(model_index_);
      }
      return;
    }
    if (id == ID_WORKSPACE_LIST && code == LBN_SELCHANGE) {
      int index = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_WORKSPACE_LIST), LB_GETCURSEL, 0, 0));
      if (index >= 0) {
        workspace_index_ = static_cast<int>(SendMessageW(GetDlgItem(hwnd_, ID_WORKSPACE_LIST), LB_GETITEMDATA,
                                                         index, 0));
      }
      return;
    }
    if (id == ID_PROVIDER_ADD) {
      CommitAll();
      ProviderSpec provider;
      provider.id = NewId();
      provider.name = "Provider " + std::to_string(working_.providers.size() + 1);
      provider.protocol = DefaultProtocol();
      working_.providers.push_back(provider);
      provider_index_ = static_cast<int>(working_.providers.size()) - 1;
      model_index_ = -1;
      RefreshProviderList();
      LoadProviderEditor(provider_index_);
      RefreshModelList();
      SetFocus(GetDlgItem(hwnd_, ID_PROVIDER_NAME));
      return;
    }
    if (id == ID_PROVIDER_REMOVE) {
      if (provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) return;
      const ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
      std::wstring prompt = L"Remove the provider \"" + Utf8ToWide(provider.name) + L"\" and its models?";
      if (MessageBoxW(hwnd_, prompt.c_str(), L"Remove provider", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
      }
      keys_.erase(provider.id);
      working_.providers.erase(working_.providers.begin() + provider_index_);
      provider_index_ = working_.providers.empty() ? -1 : 0;
      model_index_ = -1;
      RefreshProviderList();
      return;
    }
    if (id == ID_MODEL_ADD) {
      CommitAll();
      if (provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) return;
      ModelSpec model;
      model.id = NewId();
      model.name = "model";
      model.context_window = 128000;
      model.reasoning_levels = DefaultReasoningLevels();
      ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
      provider.models.push_back(model);
      model_index_ = static_cast<int>(provider.models.size()) - 1;
      RefreshModelList();
      SetFocus(GetDlgItem(hwnd_, ID_MODEL_NAME));
      return;
    }
    if (id == ID_MODEL_REMOVE) {
      if (provider_index_ < 0 || provider_index_ >= static_cast<int>(working_.providers.size())) return;
      ProviderSpec& provider = working_.providers[static_cast<std::size_t>(provider_index_)];
      if (model_index_ < 0 || model_index_ >= static_cast<int>(provider.models.size())) return;
      if (MessageBoxW(hwnd_, L"Remove this model?", L"Remove model", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
      provider.models.erase(provider.models.begin() + model_index_);
      model_index_ = provider.models.empty() ? -1 : 0;
      RefreshModelList();
      return;
    }
    if (id == ID_WORKSPACE_ADD) {
      std::wstring path = BrowseFolder(hwnd_);
      if (path.empty()) return;
      std::string utf8 = WideToUtf8(path);
      if (working_.FindWorkspaceByPath(utf8)) {
        MessageBoxW(hwnd_, L"That folder is already a workspace.", L"Workspace", MB_OK | MB_ICONINFORMATION);
        return;
      }
      WorkspaceSpec workspace;
      workspace.id = NewId();
      std::wstring name = PathFileName(path);
      workspace.name = name.empty() ? "Workspace" : WideToUtf8(name);
      workspace.path = utf8;
      working_.workspaces.push_back(workspace);
      workspace_index_ = static_cast<int>(working_.workspaces.size()) - 1;
      working_.selected_workspace = workspace.id;
      RefreshWorkspaceList();
      return;
    }
    if (id == ID_WORKSPACE_REMOVE) {
      if (workspace_index_ < 0 || workspace_index_ >= static_cast<int>(working_.workspaces.size())) return;
      const WorkspaceSpec& workspace = working_.workspaces[static_cast<std::size_t>(workspace_index_)];
      std::wstring prompt = L"Remove the workspace \"" + Utf8ToWide(workspace.name) +
                            L"\"? Its files and sessions are kept.";
      if (MessageBoxW(hwnd_, prompt.c_str(), L"Remove workspace", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
      }
      if (working_.selected_workspace == workspace.id) working_.selected_workspace.clear();
      working_.workspaces.erase(working_.workspaces.begin() + workspace_index_);
      workspace_index_ = working_.workspaces.empty() ? -1 : 0;
      RefreshWorkspaceList();
      return;
    }
    if (id == ID_PROVIDER_KEY_CLEAR) {
      SetDlgItemTextW(hwnd_, ID_PROVIDER_KEY, L"");
      return;
    }
    if (id == ID_GENERAL_DATA) {
      RevealInExplorer(FeatherHome());
      return;
    }
  }

  void CommitAll() {
    if (page_ == 0) CommitGeneral();
    if (page_ == 1) {
      CommitProviderEditor();
      CommitModelEditor();
      CommitGeneral();
    }
    if (page_ == 2) CommitGeneral();
    // General values are always visible in their own page; reading them here is safe
    // even when the page is hidden because the controls keep their state.
    CommitGeneral();
  }

  bool SaveAll() {
    CommitAll();
    for (std::size_t i = 0; i < working_.providers.size(); ++i) {
      ProviderSpec& provider = working_.providers[i];
      if (provider.name.empty()) {
        MessageBoxW(hwnd_, L"Every provider needs a name.", L"Settings", MB_OK | MB_ICONWARNING);
        SendMessageW(nav_, LB_SETCURSEL, 1, 0);
        ShowPage(1);
        provider_index_ = static_cast<int>(i);
        RefreshProviderList();
        return false;
      }
      if (provider.base_url.empty()) {
        MessageBoxW(hwnd_, L"Every provider needs a Base URL.", L"Settings", MB_OK | MB_ICONWARNING);
        SendMessageW(nav_, LB_SETCURSEL, 1, 0);
        ShowPage(1);
        provider_index_ = static_cast<int>(i);
        RefreshProviderList();
        return false;
      }
      for (ModelSpec& model : provider.models) {
        if (model.name.empty()) model.name = "model";
        if (model.reasoning_levels.empty()) model.reasoning_levels = DefaultReasoningLevels();
        if (model.context_window <= 0) {
          MessageBoxW(hwnd_, L"Every model needs a positive context window.", L"Settings", MB_OK | MB_ICONWARNING);
          SendMessageW(nav_, LB_SETCURSEL, 1, 0);
          ShowPage(1);
          provider_index_ = static_cast<int>(i);
          RefreshProviderList();
          return false;
        }
      }
    }
    for (const WorkspaceSpec& workspace : working_.workspaces) {
      if (workspace.path.empty() || !IsDirectory(Utf8ToWide(workspace.path))) {
        MessageBoxW(hwnd_, L"Every workspace needs an existing folder.", L"Settings", MB_OK | MB_ICONWARNING);
        SendMessageW(nav_, LB_SETCURSEL, 2, 0);
        ShowPage(2);
        return false;
      }
    }
    if (working_.workspaces.empty()) {
      MessageBoxW(hwnd_, L"Add at least one workspace.", L"Settings", MB_OK | MB_ICONWARNING);
      SendMessageW(nav_, LB_SETCURSEL, 2, 0);
      ShowPage(2);
      return false;
    }
    working_.Normalize();
    result_->settings = working_;
    result_->keys = keys_;
    for (const auto& item : original_keys_) {
      if (keys_.find(item.first) == keys_.end()) result_->removed_key_ids.push_back(item.first);
    }
    return true;
  }

  void Cancel() {
    done_ = true;
    accepted_ = false;
    DestroyWindow(hwnd_);
  }

  HWND hwnd_ = nullptr;
  HWND parent_ = nullptr;
  HINSTANCE instance_ = nullptr;
  HWND nav_ = nullptr;
  std::vector<HWND> page_controls_[3];
  AppSettings working_;
  SettingsResult* result_ = nullptr;
  std::map<std::string, std::string> keys_;
  std::map<std::string, std::string> original_keys_;
  int page_ = 0;
  int provider_index_ = -1;
  int model_index_ = -1;
  int workspace_index_ = -1;
  bool loading_ = false;
  bool accepted_ = false;
  bool done_ = false;
};

}  // namespace

bool ShowSettingsDialog(HWND parent, HINSTANCE instance, const AppSettings& current, SettingsResult* result) {
  if (!result) return false;
  SettingsWindow window(parent, instance, current, result);
  if (!window.Create()) return false;
  int result_code = window.Run();
  return result_code == IDOK;
}

}  // namespace feather
