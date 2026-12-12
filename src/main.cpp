#include <windows.h>
#include <commctrl.h>
#include <objidl.h>
// The Windows 7.1A GDI+ headers call unqualified min/max, which NOMINMAX removes from windows.h.
#include <algorithm>
using std::max;
using std::min;
#include <gdiplus.h>
#include <objbase.h>

#include "ui/mainwindow.h"
#include "ui/resource.h"
#include "ui/theme.h"

using namespace feather;

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show_command) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

  Gdiplus::GdiplusStartupInput gdiplus_input;
  ULONG_PTR gdiplus_token = 0;
  if (Gdiplus::GdiplusStartup(&gdiplus_token, &gdiplus_input, nullptr) != Gdiplus::Ok) {
    MessageBoxW(nullptr, L"GDI+ could not be started. Feather needs the Windows XP GDI+ runtime.",
                L"Feather", MB_OK | MB_ICONERROR);
    if (SUCCEEDED(com)) CoUninitialize();
    return 1;
  }

  INITCOMMONCONTROLSEX controls;
  controls.dwSize = sizeof(controls);
  controls.dwICC = ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES;
  InitCommonControlsEx(&controls);

  theme::Init(instance);
  if (!ChatView::Register(instance)) {
    MessageBoxW(nullptr, L"Feather could not register its conversation window.", L"Feather", MB_OK | MB_ICONERROR);
    theme::Shutdown();
    Gdiplus::GdiplusShutdown(gdiplus_token);
    if (SUCCEEDED(com)) CoUninitialize();
    return 1;
  }

  MainWindow window;
  if (!window.Create(instance, show_command)) {
    MessageBoxW(nullptr, L"Feather could not create its window.", L"Feather", MB_OK | MB_ICONERROR);
    theme::Shutdown();
    Gdiplus::GdiplusShutdown(gdiplus_token);
    if (SUCCEEDED(com)) CoUninitialize();
    return 1;
  }

  HACCEL accelerators = LoadAcceleratorsW(instance, MAKEINTRESOURCEW(IDR_FEATHER_ACCEL));
  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (!accelerators || !TranslateAcceleratorW(window.hwnd(), accelerators, &message)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }

  theme::Shutdown();
  Gdiplus::GdiplusShutdown(gdiplus_token);
  if (SUCCEEDED(com)) CoUninitialize();
  return static_cast<int>(message.wParam);
}