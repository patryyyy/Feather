#include "ui/settings.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#include "common/util.h"
#include "core/paths.h"
#include "core/providers.h"
#include "ui/resource.h"

namespace feather {
namespace {

std::wstring GetText(HWND dialog, int id) {
  HWND control = GetDlgItem(dialog, id);
  if (!control) return std::wstring();
  wchar_t class_name[64];
  GetClassNameW(control, class_name, 64);
  if (wcscmp(class_name, L"ComboBox") == 0) {
    HWND edit = FindWindowExW(control, nullptr, L"Edit", nullptr);
    if (edit) {
      int edit_length = GetWindowTextLengthW(edit);
      std::wstring edit_text(static_cast<std::size_t>(edit_length) + 1, L'\0');
      if (edit_length > 0) GetWindowTextW(edit, &edit_text[0], edit_length + 1);
      edit_text.resize(static_cast<std::size_t>(edit_length));
      if (!edit_text.empty()) return edit_text;
    }
    int selected = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
    if (selected >= 0) {
      int length = static_cast<int>(SendMessageW(control, CB_GETLBTEXTLEN, selected, 0));
      if (length >= 0) {
        std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
        SendMessageW(control, CB_GETLBTEXT, selected, reinterpret_cast<LPARAM>(&text[0]));
        text.resize(static_cast<std::size_t>(length));
        return text;
      }
    }
    return std::wstring();
  }
  int length = GetWindowTextLengthW(control);
  std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
  if (length > 0) GetWindowTextW(control, &text[0], length + 1);
  text.resize(static_cast<std::size_t>(length));
  return text;
}

void SetText(HWND dialog, int id, const std::wstring& text) {
  SetDlgItemTextW(dialog, id, text.c_str());
}

void SetTextUtf8(HWND dialog, int id, const std::string& text) {
  SetDlgItemTextW(dialog, id, Utf8ToWide(text).c_str());
}

std::string ReadUtf8(HWND dialog, int id) { return WideToUtf8(GetText(dialog, id)); }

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
  browse.lpszTitle = L"Choose the working folder for Feather";
  browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
  PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
  if (!item) return std::wstring();
  wchar_t path[MAX_PATH];
  std::wstring result;
  if (SHGetPathFromIDListW(item, path)) result = path;
  CoTaskMemFree(item);
  return result;
}

const std::vector<std::string>& ProviderValues() {
  static const std::vector<std::string> values = {"openai-responses", "openai-chat", "anthropic"};
  return values;
}

const std::vector<std::wstring>& ProviderLabels() {
  static const std::vector<std::wstring> labels = {L"OpenAI Responses", L"OpenAI Chat Completions",
                                                   L"Anthropic Messages"};
  return labels;
}

INT_PTR CALLBACK SettingsProc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) {
  SettingsResult* result = reinterpret_cast<SettingsResult*>(GetWindowLongPtrW(dialog, DWLP_USER));
  switch (message) {
    case WM_INITDIALOG: {
      result = reinterpret_cast<SettingsResult*>(lparam);
      SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(result));
      HWND parent = GetParent(dialog);
      RECT parent_rect;
      RECT rect;
      if (parent && GetWindowRect(parent, &parent_rect) && GetWindowRect(dialog, &rect)) {
        int x = parent_rect.left + (parent_rect.right - parent_rect.left - (rect.right - rect.left)) / 2;
        int y = parent_rect.top + (parent_rect.bottom - parent_rect.top - (rect.bottom - rect.top)) / 2;
        SetWindowPos(dialog, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
      }
      HWND provider = GetDlgItem(dialog, IDC_PROVIDER);
      for (const std::wstring& label : ProviderLabels()) {
        SendMessageW(provider, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
      }
      int provider_index = 0;
      for (std::size_t i = 0; i < ProviderValues().size(); ++i) {
        if (ProviderValues()[i] == result->config.provider) provider_index = static_cast<int>(i);
      }
      SendMessageW(provider, CB_SETCURSEL, provider_index, 0);

      HWND model = GetDlgItem(dialog, IDC_MODEL);
      for (const std::string& name : KnownModels()) {
        std::wstring wide = Utf8ToWide(name);
        SendMessageW(model, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide.c_str()));
      }
      SetTextUtf8(dialog, IDC_MODEL, result->config.model);
      SetTextUtf8(dialog, IDC_API_BASE, result->config.api_base);
      SetTextUtf8(dialog, IDC_KEY_ENV, result->config.api_key_env);
      SetTextUtf8(dialog, IDC_WORKDIR, result->config.workdir);
      SetText(dialog, IDC_API_KEY, L"");

      HWND effort = GetDlgItem(dialog, IDC_EFFORT);
      int effort_index = 0;
      for (std::size_t i = 0; i < ReasoningEfforts().size(); ++i) {
        std::wstring wide = Utf8ToWide(ReasoningEfforts()[i]);
        SendMessageW(effort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide.c_str()));
        if (ReasoningEfforts()[i] == result->config.reasoning_effort) effort_index = static_cast<int>(i);
      }
      SendMessageW(effort, CB_SETCURSEL, effort_index, 0);

      SetText(dialog, IDC_MAX_OUTPUT, std::to_wstring(result->config.max_output_tokens));
      SetText(dialog, IDC_TIMEOUT, std::to_wstring(result->config.bash_timeout_s));
      CheckDlgButton(dialog, IDC_STREAM, result->config.stream ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(dialog, IDC_SHOW_REASONING, result->config.show_reasoning ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(dialog, IDC_COMPACTION, result->config.compaction_enabled ? BST_CHECKED : BST_UNCHECKED);

      SendDlgItemMessageW(dialog, IDC_API_KEY, EM_SETLIMITTEXT, 4096, 0);
      SendDlgItemMessageW(dialog, IDC_API_BASE, EM_SETLIMITTEXT, 2048, 0);
      SetFocus(GetDlgItem(dialog, IDC_MODEL));
      return FALSE;
    }
    case WM_COMMAND: {
      if (!result) break;
      int id = LOWORD(wparam);
      int code = HIWORD(wparam);
      if (id == IDOK) {
        std::string provider = ProviderValues()[static_cast<std::size_t>(
            std::max(0, static_cast<int>(SendDlgItemMessageW(dialog, IDC_PROVIDER, CB_GETCURSEL, 0, 0))))];
        std::string model = ReadUtf8(dialog, IDC_MODEL);
        std::string api_base = ReadUtf8(dialog, IDC_API_BASE);
        if (model.empty()) {
          MessageBoxW(dialog, L"Choose a model.", L"Feather", MB_OK | MB_ICONINFORMATION);
          return TRUE;
        }
        if (api_base.empty()) api_base = DefaultApiBase(provider);
        result->config.provider = provider;
        result->config.model = model;
        result->config.api_base = api_base;
        result->config.api_key_env = ReadUtf8(dialog, IDC_KEY_ENV);
        result->config.workdir = ReadUtf8(dialog, IDC_WORKDIR);
        int effort_index = static_cast<int>(SendDlgItemMessageW(dialog, IDC_EFFORT, CB_GETCURSEL, 0, 0));
        if (effort_index >= 0 && effort_index < static_cast<int>(ReasoningEfforts().size())) {
          result->config.reasoning_effort = ReasoningEfforts()[static_cast<std::size_t>(effort_index)];
        }
        result->config.max_output_tokens = ClampInt(ReadUtf8(dialog, IDC_MAX_OUTPUT),
                                                    static_cast<int>(result->config.max_output_tokens), 0, 100000000);
        result->config.bash_timeout_s = ClampInt(ReadUtf8(dialog, IDC_TIMEOUT), result->config.bash_timeout_s, 1,
                                                 86400);
        result->config.stream = IsDlgButtonChecked(dialog, IDC_STREAM) == BST_CHECKED;
        result->config.show_reasoning = IsDlgButtonChecked(dialog, IDC_SHOW_REASONING) == BST_CHECKED;
        result->config.compaction_enabled = IsDlgButtonChecked(dialog, IDC_COMPACTION) == BST_CHECKED;
        result->new_key = ReadUtf8(dialog, IDC_API_KEY);
        if (!result->new_key.empty()) result->clear_key = false;
        EndDialog(dialog, IDOK);
        return TRUE;
      }
      if (id == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
      }
      if (id == IDC_BROWSE) {
        std::wstring folder = BrowseFolder(dialog);
        if (!folder.empty()) SetText(dialog, IDC_WORKDIR, folder);
        return TRUE;
      }
      if (id == IDC_CLEAR_KEY) {
        SetText(dialog, IDC_API_KEY, L"");
        result->clear_key = true;
        return TRUE;
      }
      if (id == IDC_PROVIDER && code == CBN_SELCHANGE) {
        int index = static_cast<int>(SendDlgItemMessageW(dialog, IDC_PROVIDER, CB_GETCURSEL, 0, 0));
        if (index >= 0 && index < static_cast<int>(ProviderValues().size())) {
          std::string old_base = ReadUtf8(dialog, IDC_API_BASE);
          bool is_default = false;
          for (const std::string& provider : ProviderValues()) {
            if (old_base == DefaultApiBase(provider)) is_default = true;
          }
          if (is_default || old_base.empty()) {
            SetTextUtf8(dialog, IDC_API_BASE, DefaultApiBase(ProviderValues()[static_cast<std::size_t>(index)]));
          }
        }
        return TRUE;
      }
      break;
    }
  }
  return FALSE;
}

}  // namespace

bool ShowSettingsDialog(HWND parent, SettingsResult* result) {
  return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), parent, SettingsProc,
                         reinterpret_cast<LPARAM>(result)) == IDOK;
}

}  // namespace feather