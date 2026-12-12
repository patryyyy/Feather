#pragma once

#include <windows.h>

#include <functional>
#include <utility>

namespace feather {

// Win32 synchronization rather than std::mutex/std::thread, so the same source
// is safe on Windows XP even with toolchains whose STL selects Vista-only APIs.
class CriticalSection {
 public:
  CriticalSection() { InitializeCriticalSection(&section_); }
  ~CriticalSection() { DeleteCriticalSection(&section_); }
  CriticalSection(const CriticalSection&) = delete;
  CriticalSection& operator=(const CriticalSection&) = delete;

  void Enter() { EnterCriticalSection(&section_); }
  void Leave() { LeaveCriticalSection(&section_); }

 private:
  CRITICAL_SECTION section_;
};

class CriticalLock {
 public:
  explicit CriticalLock(CriticalSection& section) : section_(section) { section_.Enter(); }
  ~CriticalLock() { section_.Leave(); }
  CriticalLock(const CriticalLock&) = delete;
  CriticalLock& operator=(const CriticalLock&) = delete;

 private:
  CriticalSection& section_;
};

class WinThread {
 public:
  WinThread() = default;
  ~WinThread() { Join(); }
  WinThread(const WinThread&) = delete;
  WinThread& operator=(const WinThread&) = delete;

  bool Start(std::function<void()> work) {
    if (handle_) Join();
    work_ = std::move(work);
    handle_ = CreateThread(nullptr, 0, &WinThread::Entry, this, 0, nullptr);
    return handle_ != nullptr;
  }

  void Join() {
    if (!handle_) return;
    WaitForSingleObject(handle_, INFINITE);
    CloseHandle(handle_);
    handle_ = nullptr;
    work_ = nullptr;
  }

  bool Running() const { return handle_ != nullptr; }

 private:
  static DWORD WINAPI Entry(LPVOID parameter) {
    WinThread* thread = static_cast<WinThread*>(parameter);
    if (thread->work_) thread->work_();
    return 0;
  }

  HANDLE handle_ = nullptr;
  std::function<void()> work_;
};

}  // namespace feather