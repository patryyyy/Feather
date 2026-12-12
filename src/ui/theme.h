#pragma once

#include <windows.h>
#include <objidl.h>
// The Windows 7.1A GDI+ headers call unqualified min/max, which NOMINMAX removes from windows.h.
#include <algorithm>
using std::max;
using std::min;
#include <gdiplus.h>

#include <string>

namespace feather {
namespace theme {

void Init(HINSTANCE instance);
void Shutdown();
int Scale(int value);
int Dpi();

Gdiplus::Font* Font(int px, bool bold = false, bool mono = false, bool italic = false);
HFONT UiFont(int px, bool bold = false);
HBRUSH Brush(COLORREF color);
Gdiplus::Color Color(COLORREF color);
Gdiplus::Color Color(int r, int g, int b, int a = 255);

COLORREF Bg();
COLORREF Sidebar();
COLORREF Panel();
COLORREF PanelAlt();
COLORREF Border();
COLORREF Text();
COLORREF Muted();
COLORREF Accent();
COLORREF AccentDark();
COLORREF AccentSoft();
COLORREF CodeBg();
COLORREF ErrorBg();
COLORREF ErrorText();

std::wstring Elide(const std::wstring& text, std::size_t limit);
std::wstring ToWide(const std::string& text);
std::string ToUtf8(const std::wstring& text);

}  // namespace theme
}  // namespace feather