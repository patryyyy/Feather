#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "common/winthread.h"
#include "core/agent.h"
#include "core/config.h"
#include "core/session.h"
#include "ui/chatview.h"

namespace feather {

class MainWindow : public AgentCallbacks {
 public:
  MainWindow();
  ~MainWindow();

  bool Create(HINSTANCE instance, int show_command);
  HWND hwnd() const { return hwnd_; }

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

  void OnCreate();
  void OnSize();
  void OnPaint();
  void OnCommand(WPARAM wparam, LPARAM lparam);
  void OnNotify(LPARAM lparam);
  void OnDrawItem(LPARAM lparam);
  void OnMeasureItem(LPARAM lparam);
  void OnClose();
  void OnDestroy();
  void OnDeltaNotify();
  void OnStatusNotify(LPARAM lparam);
  void OnTurnEndNotify(LPARAM lparam);
  void OnToolStartNotify(LPARAM lparam);
  void OnToolEndNotify(LPARAM lparam);

  void BuildMenu();
  void CreateChildren();
  void LayoutChildren();
  void ApplyFonts();
  void RefreshSessions();
  void LoadSession(const std::string& id);
  void NewSession();
  void SendMessageText();
  void StopTurn();
  void OpenFolder();
  void OpenSettings();
  void RevealDataFolder();
  void ShowAbout();
  void RebuildChatFromSession();
  void UpdateHeader();
  void UpdateStatusBar(const Meta& meta, double live_elapsed);
  void SetBusy(bool busy);
  void SaveUiState();
  void LoadUiState();
  void SelectSessionInList(const std::string& id);
  std::wstring EditText() const;
  void SetStatusText(const std::wstring& text);
  void ShowTurnResult(const std::string& status, const std::string& summary);

  // AgentCallbacks: called from the worker thread.
  void OnDelta(const std::string& kind, const std::string& text) override;
  void OnToolStart(const std::string& name, const std::string& description,
                   const std::string& command) override;
  void OnToolEnd(const std::string& name, int exit_code, const std::string& output) override;
  void OnStatus(const Meta& meta, double live_elapsed_s) override;
  void OnTurnEnd(const std::string& status, const std::string& summary) override;

  HINSTANCE instance_ = nullptr;
  HWND hwnd_ = nullptr;
  HWND brand_label_ = nullptr;
  HWND sessions_label_ = nullptr;
  HWND new_button_ = nullptr;
  HWND footer_label_ = nullptr;
  HWND session_list_ = nullptr;
  HWND title_label_ = nullptr;
  HWND path_label_ = nullptr;
  HWND folder_button_ = nullptr;
  HWND settings_button_ = nullptr;
  HWND chat_view_ = nullptr;
  HWND input_edit_ = nullptr;
  HWND send_button_ = nullptr;
  HWND stop_button_ = nullptr;
  HWND status_bar_ = nullptr;
  HWND hint_label_ = nullptr;

  ChatView chat_;
  Config global_config_;
  Session session_;
  std::unique_ptr<Agent> agent_;
  std::vector<SessionInfo> sessions_;
  std::string selected_id_;
  bool running_ = false;
  bool show_reasoning_ = true;
  bool closing_ = false;
  WNDPROC edit_proc_ = nullptr;
  RECT startup_bounds_ = {0, 0, 0, 0};
  bool has_startup_bounds_ = false;

  CriticalSection queue_mutex_;
  std::vector<std::pair<std::string, std::string>> pending_deltas_;
  bool delta_posted_ = false;
  bool pending_turn_end_ = false;
  std::string pending_turn_status_;
  std::string pending_turn_summary_;
};

}  // namespace feather