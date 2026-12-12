#include "ui/theme.h"

#include <map>

#include "common/util.h"

namespace feather {
namespace theme {
namespace {

int g_dpi = 96;
std::map<int, Gdiplus::Font*>* g_fonts = nullptr;
std::map<int, HFONT>* g_ui_fonts = nullptr;
std::map<COLORREF, HBRUSH>* g_brushes = nullptr;
Gdiplus::FontFamily* g_sans = nullptr;
Gdiplus::FontFamily* g_mono = nullptr;
Gdiplus::FontFamily* g_sans_bold = nullptr;

int FontKey(int px, bool bold, bool mono, bool italic) {
  return (px & 0xFFFF) | (bold ? 0x10000 : 0) | (mono ? 0x20000 : 0) | (italic ? 0x40000 : 0);
}

}  // namespace

void Init(HINSTANCE) {
  HDC dc = GetDC(nullptr);
  g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
  ReleaseDC(nullptr, dc);
  if (g_dpi <= 0) g_dpi = 96;
  g_fonts = new std::map<int, Gdiplus::Font*>();
  g_ui_fonts = new std::map<int, HFONT>();
  g_brushes = new std::map<COLORREF, HBRUSH>();
  g_sans = new Gdiplus::FontFamily(L"Tahoma");
  if (!g_sans->IsAvailable()) {
    delete g_sans;
    g_sans = new Gdiplus::FontFamily(L"Arial");
  }
  g_sans_bold = new Gdiplus::FontFamily(L"Tahoma");
  if (!g_sans_bold->IsAvailable()) {
    delete g_sans_bold;
    g_sans_bold = new Gdiplus::FontFamily(L"Arial");
  }
  g_mono = new Gdiplus::FontFamily(L"Consolas");
  if (!g_mono->IsAvailable()) {
    delete g_mono;
    g_mono = new Gdiplus::FontFamily(L"Courier New");
  }
  if (!g_mono->IsAvailable()) {
    delete g_mono;
    g_mono = new Gdiplus::FontFamily(L"Lucida Console");
  }
}

void Shutdown() {
  if (g_fonts) {
    for (auto& item : *g_fonts) delete item.second;
    delete g_fonts;
    g_fonts = nullptr;
  }
  if (g_ui_fonts) {
    for (auto& item : *g_ui_fonts) DeleteObject(item.second);
    delete g_ui_fonts;
    g_ui_fonts = nullptr;
  }
  if (g_brushes) {
    for (auto& item : *g_brushes) DeleteObject(item.second);
    delete g_brushes;
    g_brushes = nullptr;
  }
  delete g_sans;
  delete g_sans_bold;
  delete g_mono;
  g_sans = g_sans_bold = g_mono = nullptr;
}

int Scale(int value) { return MulDiv(value, g_dpi, 96); }
int Dpi() { return g_dpi; }

Gdiplus::Font* Font(int px, bool bold, bool mono, bool italic) {
  int key = FontKey(px, bold, mono, italic);
  auto it = g_fonts->find(key);
  if (it != g_fonts->end()) return it->second;
  Gdiplus::FontFamily* family = mono ? g_mono : (bold ? g_sans_bold : g_sans);
  INT style = Gdiplus::FontStyleRegular;
  if (bold) style |= Gdiplus::FontStyleBold;
  if (italic) style |= Gdiplus::FontStyleItalic;
  Gdiplus::Font* font = new Gdiplus::Font(family, static_cast<Gdiplus::REAL>(px), style, Gdiplus::UnitPixel);
  if (font->GetLastStatus() != Gdiplus::Ok) {
    delete font;
    font = new Gdiplus::Font(Gdiplus::FontFamily::GenericSansSerif(), static_cast<Gdiplus::REAL>(px), style,
                             Gdiplus::UnitPixel);
  }
  (*g_fonts)[key] = font;
  return font;
}

HFONT UiFont(int px, bool bold) {
  int key = FontKey(px, bold, false, false);
  auto it = g_ui_fonts->find(key);
  if (it != g_ui_fonts->end()) return it->second;
  HFONT font = CreateFontW(-Scale(px), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, L"Tahoma");
  (*g_ui_fonts)[key] = font;
  return font;
}

HBRUSH Brush(COLORREF color) {
  auto it = g_brushes->find(color);
  if (it != g_brushes->end()) return it->second;
  HBRUSH brush = CreateSolidBrush(color);
  (*g_brushes)[color] = brush;
  return brush;
}

Gdiplus::Color Color(COLORREF color) {
  return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

Gdiplus::Color Color(int r, int g, int b, int a) {
  return Gdiplus::Color(static_cast<BYTE>(a), static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b));
}

COLORREF Bg() { return RGB(251, 249, 244); }
COLORREF Sidebar() { return RGB(242, 239, 232); }
COLORREF Panel() { return RGB(245, 243, 237); }
COLORREF PanelAlt() { return RGB(239, 236, 228); }
COLORREF Border() { return RGB(226, 221, 211); }
COLORREF Text() { return RGB(45, 41, 35); }
COLORREF Muted() { return RGB(124, 117, 106); }
COLORREF Accent() { return RGB(198, 95, 67); }
COLORREF AccentDark() { return RGB(164, 72, 48); }
COLORREF AccentSoft() { return RGB(248, 230, 222); }
COLORREF CodeBg() { return RGB(240, 237, 229); }
COLORREF ErrorBg() { return RGB(252, 238, 236); }
COLORREF ErrorText() { return RGB(164, 55, 44); }

std::wstring Elide(const std::wstring& text, std::size_t limit) {
  if (text.size() <= limit) return text;
  std::wstring out = text.substr(0, limit);
  while (!out.empty() && out.back() == L' ') out.pop_back();
  out += L"…";
  return out;
}

std::wstring ToWide(const std::string& text) { return Utf8ToWide(text); }
std::string ToUtf8(const std::wstring& text) { return WideToUtf8(text); }

}  // namespace theme
}  // namespace feather