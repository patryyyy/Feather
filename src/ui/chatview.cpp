#include "ui/chatview.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "common/util.h"
#include "ui/theme.h"

namespace feather {
namespace {

const wchar_t* kChatClass = L"FeatherChatView";

struct MdBlock {
  enum class Kind { Paragraph, Heading, Bullet, Quote, Code };
  Kind kind = Kind::Paragraph;
  std::wstring text;
};

bool StartsWithW(const std::wstring& text, const wchar_t* prefix) {
  return text.rfind(prefix, 0) == 0;
}

std::wstring StripInline(const std::wstring& text) {
  std::wstring out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size();) {
    if (text[i] == L'!' && i + 1 < text.size() && text[i + 1] == L'[') {
      std::size_t close = text.find(L']', i + 2);
      std::size_t open = close == std::wstring::npos ? std::wstring::npos : text.find(L"(", close);
      std::size_t end = open == std::wstring::npos ? std::wstring::npos : text.find(L")", open);
      if (end != std::wstring::npos) {
        out += text.substr(i + 2, close - i - 2);
        i = end + 1;
        continue;
      }
    }
    if (text[i] == L'[') {
      std::size_t close = text.find(L']', i + 1);
      std::size_t open = close == std::wstring::npos ? std::wstring::npos : text.find(L"(", close);
      std::size_t end = open == std::wstring::npos ? std::wstring::npos : text.find(L")", open);
      if (end != std::wstring::npos) {
        std::wstring label = text.substr(i + 1, close - i - 1);
        std::wstring url = text.substr(open + 1, end - open - 1);
        out += label;
        if (!url.empty() && url != label) {
          out += L" (";
          out += url;
          out += L")";
        }
        i = end + 1;
        continue;
      }
    }
    if (text[i] == L'*' && i + 1 < text.size() && text[i + 1] == L'*') {
      i += 2;
      continue;
    }
    if (text[i] == L'_' && i + 1 < text.size() && text[i + 1] == L'_') {
      i += 2;
      continue;
    }
    if (text[i] == L'`') {
      ++i;
      continue;
    }
    if (text[i] == L'<') {
      std::size_t end = text.find(L'>', i + 1);
      if (end != std::wstring::npos) {
        i = end + 1;
        continue;
      }
    }
    out.push_back(text[i]);
    ++i;
  }
  return out;
}

std::vector<MdBlock> ParseMarkdown(const std::wstring& text) {
  std::vector<MdBlock> blocks;
  std::vector<std::string> raw_lines = SplitLines(WideToUtf8(text));
  std::wstring paragraph;
  std::wstring code;
  bool in_code = false;
  bool code_started = false;
  auto flush_paragraph = [&]() {
    std::string cleaned8 = Trim(WideToUtf8(StripInline(paragraph)));
    if (!cleaned8.empty()) {
      MdBlock block;
      block.kind = MdBlock::Kind::Paragraph;
      block.text = Utf8ToWide(cleaned8);
      blocks.push_back(block);
    }
    paragraph.clear();
  };
  auto flush_code = [&]() {
    MdBlock block;
    block.kind = MdBlock::Kind::Code;
    block.text = code;
    blocks.push_back(block);
    code.clear();
  };
  for (const std::string& utf8 : raw_lines) {
    std::wstring line = Utf8ToWide(utf8);
    if (StartsWithW(line, L"```")) {
      if (in_code) {
        flush_code();
        in_code = false;
        code_started = false;
      } else {
        flush_paragraph();
        in_code = true;
        code_started = true;
      }
      continue;
    }
    if (in_code) {
      if (code_started && !code.empty()) code.push_back(L'\n');
      code += line;
      code_started = true;
      continue;
    }
    std::wstring trimmed = Utf8ToWide(Trim(utf8));
    if (trimmed.empty()) {
      flush_paragraph();
      continue;
    }
    if (StartsWithW(trimmed, L"#")) {
      flush_paragraph();
      std::size_t start = 0;
      while (start < trimmed.size() && trimmed[start] == L'#') ++start;
      while (start < trimmed.size() && trimmed[start] == L' ') ++start;
      MdBlock block;
      block.kind = MdBlock::Kind::Heading;
      block.text = StripInline(trimmed.substr(start));
      blocks.push_back(block);
      continue;
    }
    if (StartsWithW(trimmed, L"- ") || StartsWithW(trimmed, L"* ")) {
      flush_paragraph();
      MdBlock block;
      block.kind = MdBlock::Kind::Bullet;
      block.text = StripInline(trimmed.substr(2));
      blocks.push_back(block);
      continue;
    }
    if (StartsWithW(trimmed, L"> ")) {
      flush_paragraph();
      MdBlock block;
      block.kind = MdBlock::Kind::Quote;
      block.text = StripInline(trimmed.substr(2));
      blocks.push_back(block);
      continue;
    }
    bool numbered = false;
    std::size_t digits = 0;
    while (digits < trimmed.size() && trimmed[digits] >= L'0' && trimmed[digits] <= L'9') ++digits;
    if (digits > 0 && digits + 2 <= trimmed.size() && trimmed[digits] == L'.' && trimmed[digits + 1] == L' ') {
      numbered = true;
    }
    if (numbered) {
      flush_paragraph();
      MdBlock block;
      block.kind = MdBlock::Kind::Bullet;
      block.text = StripInline(trimmed.substr(digits + 2));
      blocks.push_back(block);
      continue;
    }
    if (!paragraph.empty()) paragraph.push_back(L' ');
    paragraph += trimmed;
  }
  flush_paragraph();
  if (in_code) flush_code();
  return blocks;
}

void BuildRoundedRect(Gdiplus::GraphicsPath* path, const Gdiplus::RectF& rect, float radius) {
  float r = std::min(radius, std::min(rect.Width, rect.Height) / 2.0f);
  path->AddArc(rect.X, rect.Y, r, r, 180, 90);
  path->AddArc(rect.X + rect.Width - r, rect.Y, r, r, 270, 90);
  path->AddArc(rect.X + rect.Width - r, rect.Y + rect.Height - r, r, r, 0, 90);
  path->AddArc(rect.X, rect.Y + rect.Height - r, r, r, 90, 90);
  path->CloseFigure();
}

}  // namespace

bool ChatView::Register(HINSTANCE instance) {
  WNDCLASSEXW wc;
  std::memset(&wc, 0, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = &ChatView::WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  wc.lpszClassName = kChatClass;
  return RegisterClassExW(&wc) != 0;
}

HWND ChatView::Create(HWND parent, int id) {
  hwnd_ = CreateWindowExW(0, kChatClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPSIBLINGS, 0, 0, 100, 100,
                          parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, this);
  return hwnd_;
}

LRESULT CALLBACK ChatView::WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    CREATESTRUCTW* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    ChatView* view = reinterpret_cast<ChatView*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(view));
    view->hwnd_ = hwnd;
  }
  ChatView* view = reinterpret_cast<ChatView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!view) return DefWindowProcW(hwnd, message, wparam, lparam);
  return view->HandleMessage(message, wparam, lparam);
}

LRESULT ChatView::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      OnPaint();
      return 0;
    case WM_SIZE:
      Rebuild();
      return 0;
    case WM_VSCROLL:
      OnVScroll(wparam);
      return 0;
    case WM_MOUSEWHEEL:
      OnMouseWheel(wparam);
      return 0;
    case WM_CONTEXTMENU: {
      HMENU menu = CreatePopupMenu();
      AppendMenuW(menu, MF_STRING, 1, L"Copy conversation");
      POINT point;
      GetCursorPos(&point);
      int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd_, nullptr);
      DestroyMenu(menu);
      if (command == 1) CopyAll();
      return 0;
    }
    case WM_LBUTTONDOWN:
      SetFocus(hwnd_);
      return 0;
  }
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void ChatView::SetShowReasoning(bool show) {
  show_reasoning_ = show;
  Rebuild();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::SetEntries(std::vector<ChatEntry> entries) {
  entries_ = std::move(entries);
  stick_bottom_ = true;
  Rebuild();
  ScrollToBottom();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::AddEntry(ChatEntry entry) {
  bool at_bottom = stick_bottom_;
  entries_.push_back(std::move(entry));
  stick_bottom_ = at_bottom;
  Rebuild();
  if (stick_bottom_) ScrollToBottom();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::FinalizeStreaming() {
  for (auto& entry : entries_) entry.streaming = false;
}

void ChatView::UpdateLastToolOutput(const std::wstring& output) {
  for (std::size_t i = entries_.size(); i-- > 0;) {
    if (entries_[i].kind == ChatEntry::Kind::Tool) {
      entries_[i].detail = output;
      entries_[i].streaming = false;
      break;
    }
  }
  Rebuild();
  if (stick_bottom_) ScrollToBottom();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::AppendDelta(const std::string& kind, const std::string& text) {
  bool at_bottom = stick_bottom_;
  if (kind == "reset") {
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [](const ChatEntry& entry) { return entry.streaming; }),
                   entries_.end());
    Rebuild();
    if (at_bottom) ScrollToBottom();
    InvalidateRect(hwnd_, nullptr, FALSE);
    return;
  }
  std::wstring wide = Utf8ToWide(text);
  if (wide.empty()) return;
  if (kind == "reasoning") {
    if (!entries_.empty() && entries_.back().kind == ChatEntry::Kind::Reasoning && entries_.back().streaming) {
      entries_.back().text += wide;
    } else {
      ChatEntry entry;
      entry.kind = ChatEntry::Kind::Reasoning;
      entry.text = wide;
      entry.streaming = true;
      entries_.push_back(std::move(entry));
    }
  } else {
    if (!entries_.empty() && entries_.back().kind == ChatEntry::Kind::Assistant && entries_.back().streaming) {
      entries_.back().text += wide;
    } else {
      ChatEntry entry;
      entry.kind = ChatEntry::Kind::Assistant;
      entry.text = wide;
      entry.streaming = true;
      entries_.push_back(std::move(entry));
    }
  }
  Rebuild();
  if (at_bottom) ScrollToBottom();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::ScrollToBottom() {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int page = rc.bottom - rc.top;
  int max_scroll = std::max(0, total_height_ - page);
  scroll_y_ = max_scroll;
  SCROLLINFO info;
  std::memset(&info, 0, sizeof(info));
  info.cbSize = sizeof(info);
  info.fMask = SIF_POS;
  info.nPos = scroll_y_;
  SetScrollInfo(hwnd_, SB_VERT, &info, TRUE);
  stick_bottom_ = true;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::MakeTextFormat(Gdiplus::StringFormat* format) {
  format->SetFormatFlags(Gdiplus::StringFormatFlagsLineLimit);
  format->SetTrimming(Gdiplus::StringTrimmingNone);
  format->SetAlignment(Gdiplus::StringAlignmentNear);
  format->SetLineAlignment(Gdiplus::StringAlignmentNear);
}

Gdiplus::SizeF ChatView::MeasureText(const std::wstring& text, Gdiplus::Font* font, float width, bool wrap) {
  if (text.empty()) return Gdiplus::SizeF(0, 0);
  Gdiplus::Bitmap bitmap(1, 1);
  Gdiplus::Graphics graphics(&bitmap);
  Gdiplus::StringFormat format;
  MakeTextFormat(&format);
  if (!wrap) format.SetFormatFlags(format.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap);
  Gdiplus::RectF layout(0, 0, wrap ? width : 100000.0f, 100000.0f);
  Gdiplus::RectF bounds;
  graphics.MeasureString(text.c_str(), -1, font, layout, &format, &bounds);
  return Gdiplus::SizeF(std::max(1.0f, bounds.Width), std::max(1.0f, bounds.Height));
}

void ChatView::AddLabel(const std::wstring& text, float x, float* y) {
  Block block;
  block.text = text;
  block.font = theme::Font(theme::Scale(11), true);
  block.color = theme::Color(theme::Accent());
  Gdiplus::SizeF size = MeasureText(text, block.font, 100000, false);
  block.rect = Gdiplus::RectF(x, *y, size.Width, size.Height);
  block.text_rect = block.rect;
  blocks_.push_back(block);
  *y += size.Height + theme::Scale(3);
}

void ChatView::AddPlain(const std::wstring& text, Gdiplus::Font* font, Gdiplus::Color color, float x, float width,
                        float padding, Gdiplus::Color background, bool rounded, bool border, float* y) {
  if (text.empty()) return;
  width = std::max(40.0f, width);
  float inner = std::max(20.0f, width - padding * 2);
  Gdiplus::SizeF size = MeasureText(text, font, inner, true);
  Block block;
  block.text = text;
  block.font = font;
  block.color = color;
  block.background = background;
  block.border = theme::Color(theme::Border());
  block.has_border = border;
  block.rounded = rounded;
  block.rect = Gdiplus::RectF(x, *y, width, size.Height + padding * 2);
  block.text_rect = Gdiplus::RectF(x + padding, *y + padding, inner, size.Height);
  block.align = Gdiplus::StringAlignmentNear;
  blocks_.push_back(block);
  *y += block.rect.Height + theme::Scale(7);
}

void ChatView::AddBubble(const std::wstring& text, float* y) {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  float margin = static_cast<float>(theme::Scale(28));
  float max_width = (static_cast<float>(rc.right) - margin * 2) * 0.78f;
  max_width = std::max(80.0f, max_width);
  Gdiplus::Font* font = theme::Font(theme::Scale(14));
  float padding = static_cast<float>(theme::Scale(12));
  Gdiplus::SizeF natural = MeasureText(text, font, 0, false);
  float width = std::min(max_width, natural.Width + padding * 2 + 2);
  width = std::max(width, static_cast<float>(theme::Scale(80)));
  Gdiplus::SizeF size = MeasureText(text, font, width - padding * 2, true);
  Block block;
  block.text = text;
  block.font = font;
  block.color = theme::Color(theme::Text());
  block.background = theme::Color(theme::AccentSoft());
  block.rounded = true;
  block.rect = Gdiplus::RectF(static_cast<float>(rc.right) - margin - width, *y, width, size.Height + padding * 2);
  block.text_rect = Gdiplus::RectF(block.rect.X + padding, block.rect.Y + padding, width - padding * 2, size.Height);
  block.align = Gdiplus::StringAlignmentNear;
  blocks_.push_back(block);
  *y += block.rect.Height + theme::Scale(16);
}

void ChatView::AddCode(const std::wstring& text, float* y, bool prefixed) {
  if (text.empty()) return;
  RECT rc;
  GetClientRect(hwnd_, &rc);
  float margin = static_cast<float>(theme::Scale(28));
  float width = static_cast<float>(rc.right) - margin * 2;
  width = std::max(40.0f, width);
  std::wstring body = prefixed ? L"$ " + text : text;
  Gdiplus::Font* font = theme::Font(theme::Scale(12), false, true);
  float padding = static_cast<float>(theme::Scale(10));
  Gdiplus::SizeF size = MeasureText(body, font, width - padding * 2, true);
  Block block;
  block.text = body;
  block.font = font;
  block.color = theme::Color(theme::Text());
  block.background = theme::Color(theme::CodeBg());
  block.rounded = true;
  block.code = true;
  block.rect = Gdiplus::RectF(margin, *y, width, size.Height + padding * 2);
  block.text_rect = Gdiplus::RectF(margin + padding, *y + padding, width - padding * 2, size.Height);
  block.align = Gdiplus::StringAlignmentNear;
  blocks_.push_back(block);
  *y += block.rect.Height + theme::Scale(7);
}

void ChatView::AddMarkdown(const std::wstring& text, float* y) {
  for (const MdBlock& md : ParseMarkdown(text)) {
    switch (md.kind) {
      case MdBlock::Kind::Heading:
        AddPlain(md.text, theme::Font(theme::Scale(18), true), theme::Color(theme::Text()),
                 static_cast<float>(theme::Scale(28)), static_cast<float>(width_ - theme::Scale(56)), 0,
                 Gdiplus::Color(0, 0, 0, 0), false, false, y);
        break;
      case MdBlock::Kind::Code:
        AddCode(md.text, y, false);
        break;
      case MdBlock::Kind::Bullet:
        AddPlain(L"• " + md.text, theme::Font(theme::Scale(14)), theme::Color(theme::Text()),
                 static_cast<float>(theme::Scale(36)), static_cast<float>(width_ - theme::Scale(64)), 0,
                 Gdiplus::Color(0, 0, 0, 0), false, false, y);
        break;
      case MdBlock::Kind::Quote:
        AddPlain(L"│ " + md.text, theme::Font(theme::Scale(14), false, false, true), theme::Color(theme::Muted()),
                 static_cast<float>(theme::Scale(36)), static_cast<float>(width_ - theme::Scale(64)), 0,
                 Gdiplus::Color(0, 0, 0, 0), false, false, y);
        break;
      case MdBlock::Kind::Paragraph:
        AddPlain(md.text, theme::Font(theme::Scale(14)), theme::Color(theme::Text()),
                 static_cast<float>(theme::Scale(28)), static_cast<float>(width_ - theme::Scale(56)), 0,
                 Gdiplus::Color(0, 0, 0, 0), false, false, y);
        break;
    }
  }
}

void ChatView::AddTool(const ChatEntry& entry, float* y) {
  float margin = static_cast<float>(theme::Scale(28));
  if (!entry.title.empty()) {
    AddPlain(entry.title, theme::Font(theme::Scale(11), true), theme::Color(theme::Muted()), margin,
             static_cast<float>(width_ - theme::Scale(56)), 0, Gdiplus::Color(0, 0, 0, 0), false, false, y);
  }
  if (!entry.text.empty()) AddCode(entry.text, y, true);
  if (!entry.detail.empty()) {
    std::wstring output = entry.detail;
    if (output.size() > 6000) {
      output = output.substr(0, 6000) + L"\n…[output shortened in the window]…";
    }
    AddCode(output, y, false);
  }
  *y += theme::Scale(7);
}

void ChatView::AddNotice(const ChatEntry& entry, float* y) {
  AddPlain(entry.text, theme::Font(theme::Scale(12), false, false, true), theme::Color(theme::Muted()),
           static_cast<float>(theme::Scale(28)), static_cast<float>(width_ - theme::Scale(56)),
           static_cast<float>(theme::Scale(4)), Gdiplus::Color(0, 0, 0, 0), false, false, y);
}

void ChatView::AddError(const ChatEntry& entry, float* y) {
  AddPlain(entry.text, theme::Font(theme::Scale(13)), theme::Color(theme::ErrorText()),
           static_cast<float>(theme::Scale(28)), static_cast<float>(width_ - theme::Scale(56)),
           static_cast<float>(theme::Scale(12)), theme::Color(theme::ErrorBg()), true, true, y);
}

void ChatView::Rebuild() {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  width_ = rc.right;
  blocks_.clear();
  float y = static_cast<float>(theme::Scale(20));
  for (const ChatEntry& entry : entries_) {
    switch (entry.kind) {
      case ChatEntry::Kind::User:
        AddBubble(entry.text, &y);
        break;
      case ChatEntry::Kind::Assistant:
        AddLabel(L"FEATHER", static_cast<float>(theme::Scale(28)), &y);
        if (entry.text.empty() && entry.streaming) {
          AddPlain(L"…", theme::Font(theme::Scale(14)), theme::Color(theme::Muted()),
                   static_cast<float>(theme::Scale(28)), static_cast<float>(width_ - theme::Scale(56)), 0,
                   Gdiplus::Color(0, 0, 0, 0), false, false, &y);
        } else {
          AddMarkdown(entry.text, &y);
        }
        y += theme::Scale(6);
        break;
      case ChatEntry::Kind::Reasoning:
        if (!show_reasoning_) break;
        AddLabel(L"REASONING", static_cast<float>(theme::Scale(28)), &y);
        AddPlain(entry.text, theme::Font(theme::Scale(13), false, false, true), theme::Color(theme::Muted()),
                 static_cast<float>(theme::Scale(28)), static_cast<float>(width_ - theme::Scale(56)),
                 static_cast<float>(theme::Scale(8)), theme::Color(theme::Panel()),
                 true, false, &y);
        y += theme::Scale(4);
        break;
      case ChatEntry::Kind::Tool:
        AddTool(entry, &y);
        break;
      case ChatEntry::Kind::Notice:
        AddNotice(entry, &y);
        break;
      case ChatEntry::Kind::Error:
        AddError(entry, &y);
        break;
    }
  }
  total_height_ = static_cast<int>(y + theme::Scale(24));
  UpdateScroll();
}

void ChatView::UpdateScroll() {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int page = std::max(1, static_cast<int>(rc.bottom - rc.top));
  int max_scroll = std::max(0, total_height_ - page);
  if (scroll_y_ > max_scroll) scroll_y_ = max_scroll;
  if (scroll_y_ < 0) scroll_y_ = 0;
  SCROLLINFO info;
  std::memset(&info, 0, sizeof(info));
  info.cbSize = sizeof(info);
  info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
  info.nMin = 0;
  info.nMax = std::max(0, total_height_ - 1);
  info.nPage = static_cast<UINT>(page);
  info.nPos = scroll_y_;
  SetScrollInfo(hwnd_, SB_VERT, &info, TRUE);
  stick_bottom_ = scroll_y_ >= max_scroll - 2;
}

void ChatView::OnVScroll(WPARAM wparam) {
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int page = std::max(1, static_cast<int>(rc.bottom - rc.top));
  int max_scroll = std::max(0, total_height_ - page);
  int line = theme::Scale(32);
  switch (LOWORD(wparam)) {
    case SB_LINEUP: scroll_y_ -= line; break;
    case SB_LINEDOWN: scroll_y_ += line; break;
    case SB_PAGEUP: scroll_y_ -= page - theme::Scale(40); break;
    case SB_PAGEDOWN: scroll_y_ += page - theme::Scale(40); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: scroll_y_ = HIWORD(wparam); break;
    case SB_TOP: scroll_y_ = 0; break;
    case SB_BOTTOM: scroll_y_ = max_scroll; break;
    default: break;
  }
  scroll_y_ = std::max(0, std::min(scroll_y_, max_scroll));
  stick_bottom_ = scroll_y_ >= max_scroll - 2;
  UpdateScroll();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::OnMouseWheel(WPARAM wparam) {
  int delta = GET_WHEEL_DELTA_WPARAM(wparam);
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int page = std::max(1, static_cast<int>(rc.bottom - rc.top));
  int max_scroll = std::max(0, total_height_ - page);
  scroll_y_ -= (delta / WHEEL_DELTA) * theme::Scale(60);
  scroll_y_ = std::max(0, std::min(scroll_y_, max_scroll));
  stick_bottom_ = scroll_y_ >= max_scroll - 2;
  UpdateScroll();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatView::OnPaint() {
  PAINTSTRUCT paint;
  HDC hdc = BeginPaint(hwnd_, &paint);
  RECT rc;
  GetClientRect(hwnd_, &rc);
  int width = rc.right - rc.left;
  int height = rc.bottom - rc.top;
  if (width <= 0 || height <= 0) {
    EndPaint(hwnd_, &paint);
    return;
  }

  HDC memory = CreateCompatibleDC(hdc);
  HBITMAP bitmap = CreateCompatibleBitmap(hdc, width, height);
  HBITMAP old_bitmap = static_cast<HBITMAP>(SelectObject(memory, bitmap));
  {
    Gdiplus::Graphics graphics(memory);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    Gdiplus::SolidBrush background(theme::Color(theme::Bg()));
    graphics.FillRectangle(&background, 0, 0, width, height);
    graphics.TranslateTransform(0.0f, -static_cast<Gdiplus::REAL>(scroll_y_));
    Gdiplus::RectF viewport(0, static_cast<Gdiplus::REAL>(scroll_y_), static_cast<Gdiplus::REAL>(width),
                            static_cast<Gdiplus::REAL>(height));
    for (const Block& block : blocks_) {
      Gdiplus::RectF visible = block.rect;
      visible.Intersect(viewport);
      if (visible.IsEmptyArea()) continue;
      if (block.background.GetA() > 0) {
        Gdiplus::SolidBrush brush(block.background);
        if (block.rounded) {
          Gdiplus::GraphicsPath path;
          BuildRoundedRect(&path, block.rect, static_cast<float>(theme::Scale(8)));
          graphics.FillPath(&brush, &path);
          if (block.has_border) {
            Gdiplus::Pen pen(block.border, 1.0f);
            graphics.DrawPath(&pen, &path);
          }
        } else {
          graphics.FillRectangle(&brush, block.rect);
          if (block.has_border) {
            Gdiplus::Pen pen(block.border, 1.0f);
            graphics.DrawRectangle(&pen, block.rect);
          }
        }
      }
      Gdiplus::SolidBrush text_brush(block.color);
      Gdiplus::StringFormat block_format;
      MakeTextFormat(&block_format);
      block_format.SetAlignment(block.align);
      graphics.DrawString(block.text.c_str(), -1, block.font, block.text_rect, &block_format, &text_brush);
    }
  }
  BitBlt(hdc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
  SelectObject(memory, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(memory);
  EndPaint(hwnd_, &paint);
}

void ChatView::CopyAll() {
  std::wstring text;
  for (const ChatEntry& entry : entries_) {
    switch (entry.kind) {
      case ChatEntry::Kind::User:
        text += L"You:\n" + entry.text + L"\n\n";
        break;
      case ChatEntry::Kind::Assistant:
        text += L"Feather:\n" + entry.text + L"\n\n";
        break;
      case ChatEntry::Kind::Reasoning:
        text += L"[Reasoning]\n" + entry.text + L"\n\n";
        break;
      case ChatEntry::Kind::Tool:
        text += L"[Tool] " + entry.title + L"\n" + entry.text + L"\n" + entry.detail + L"\n\n";
        break;
      case ChatEntry::Kind::Notice:
        text += L"[Notice] " + entry.text + L"\n\n";
        break;
      case ChatEntry::Kind::Error:
        text += L"[Error] " + entry.text + L"\n\n";
        break;
    }
  }
  if (text.empty()) return;
  if (!OpenClipboard(hwnd_)) return;
  EmptyClipboard();
  SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (memory) {
    void* target = GlobalLock(memory);
    if (target) {
      std::memcpy(target, text.c_str(), bytes);
      GlobalUnlock(memory);
      SetClipboardData(CF_UNICODETEXT, memory);
    } else {
      GlobalFree(memory);
    }
  }
  CloseClipboard();
}

}  // namespace feather