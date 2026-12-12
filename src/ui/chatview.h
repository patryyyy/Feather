#pragma once

#include <windows.h>
#include <objidl.h>
// The Windows 7.1A GDI+ headers call unqualified min/max, which NOMINMAX removes from windows.h.
#include <algorithm>
using std::max;
using std::min;
#include <gdiplus.h>

#include <string>
#include <vector>

namespace feather {

struct ChatEntry {
  enum class Kind { User, Assistant, Reasoning, Tool, Notice, Error };
  Kind kind = Kind::Assistant;
  std::wstring text;
  std::wstring title;
  std::wstring detail;
  bool streaming = false;
};

class ChatView {
 public:
  static bool Register(HINSTANCE instance);
  HWND Create(HWND parent, int id);
  void SetEntries(std::vector<ChatEntry> entries);
  void AddEntry(ChatEntry entry);
  void AppendDelta(const std::string& kind, const std::string& text);
  void FinalizeStreaming();
  void UpdateLastToolOutput(const std::wstring& output);
  void SetShowReasoning(bool show);
  void ScrollToBottom();
  void CopyAll();
  std::vector<ChatEntry> Entries() const { return entries_; }

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);
  void Rebuild();
  void UpdateScroll();
  void OnPaint();
  void OnVScroll(WPARAM wparam);
  void OnMouseWheel(WPARAM wparam);

  struct Block {
    std::wstring text;
    Gdiplus::Font* font = nullptr;
    Gdiplus::Color color;
    Gdiplus::Color background;
    Gdiplus::Color border;
    Gdiplus::RectF rect;
    Gdiplus::RectF text_rect;
    bool rounded = false;
    bool has_border = false;
    bool code = false;
    Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear;
  };

  void AddLabel(const std::wstring& text, float x, float* y);
  void AddPlain(const std::wstring& text, Gdiplus::Font* font, Gdiplus::Color color, float x, float width,
                float padding, Gdiplus::Color background, bool rounded, bool border, float* y);
  void AddBubble(const std::wstring& text, float* y);
  void AddMarkdown(const std::wstring& text, float* y);
  void AddCode(const std::wstring& text, float* y, bool prefixed);
  void AddTool(const ChatEntry& entry, float* y);
  void AddNotice(const ChatEntry& entry, float* y);
  void AddError(const ChatEntry& entry, float* y);
  static Gdiplus::SizeF MeasureText(const std::wstring& text, Gdiplus::Font* font, float width, bool wrap);
  static void MakeTextFormat(Gdiplus::StringFormat* format);

  HWND hwnd_ = nullptr;
  std::vector<ChatEntry> entries_;
  std::vector<Block> blocks_;
  int scroll_y_ = 0;
  int total_height_ = 0;
  bool stick_bottom_ = true;
  bool show_reasoning_ = true;
  int width_ = 0;
};

}  // namespace feather