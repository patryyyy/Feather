#include "core/shell.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "common/util.h"
#include "core/http.h"

namespace feather {
namespace {

std::wstring ComSpec() {
  wchar_t buffer[MAX_PATH];
  DWORD length = GetEnvironmentVariableW(L"ComSpec", buffer, MAX_PATH);
  if (length > 0 && length < MAX_PATH) return std::wstring(buffer, length);
  wchar_t system[MAX_PATH];
  length = GetWindowsDirectoryW(system, MAX_PATH);
  if (length > 0 && length < MAX_PATH) return PathJoin(std::wstring(system, length), L"System32\\cmd.exe");
  return L"cmd.exe";
}

bool LooksLikeUtf8(const std::string& text) {
  std::size_t i = 0;
  while (i < text.size()) {
    unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    int extra = 0;
    if ((c & 0xE0) == 0xC0) extra = 1;
    else if ((c & 0xF0) == 0xE0) extra = 2;
    else if ((c & 0xF8) == 0xF0) extra = 3;
    else return false;
    if (i + static_cast<std::size_t>(extra) >= text.size()) return false;
    for (int k = 1; k <= extra; ++k) {
      if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
    }
    i += static_cast<std::size_t>(extra) + 1;
  }
  return true;
}

std::string ToUtf8FromConsole(const std::string& raw) {
  if (raw.empty() || LooksLikeUtf8(raw)) return raw;
  UINT code_page = GetOEMCP();
  int wide_count = MultiByteToWideChar(code_page, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
  if (wide_count <= 0) return raw;
  std::wstring wide(static_cast<std::size_t>(wide_count), L'\0');
  MultiByteToWideChar(code_page, 0, raw.data(), static_cast<int>(raw.size()), &wide[0], wide_count);
  return WideToUtf8(wide);
}

std::string ConsoleEncode(const std::string& utf8) {
  std::wstring wide = Utf8ToWide(utf8);
  if (wide.empty()) return utf8;
  int count = WideCharToMultiByte(GetOEMCP(), 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                  nullptr);
  if (count <= 0) return utf8;
  std::string out(static_cast<std::size_t>(count), '\0');
  WideCharToMultiByte(GetOEMCP(), 0, wide.data(), static_cast<int>(wide.size()), &out[0], count, nullptr, nullptr);
  return out;
}

void DrainPipe(HANDLE pipe, std::string* raw, std::FILE* file, bool* capped, std::size_t cap) {
  char buffer[16384];
  while (true) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) || available == 0) break;
    DWORD want = std::min<DWORD>(available, static_cast<DWORD>(sizeof(buffer)));
    DWORD read = 0;
    if (!::ReadFile(pipe, buffer, want, &read, nullptr) || read == 0) break;
    if (file) std::fwrite(buffer, 1, read, file);
    if (raw->size() < cap) {
      std::size_t keep = std::min<std::size_t>(read, cap - raw->size());
      raw->append(buffer, keep);
      if (keep < read) *capped = true;
    } else {
      *capped = true;
    }
  }
}

}  // namespace

ShellResult ShellRunner::Run(const std::string& command, const std::wstring& cwd, int timeout_s,
                             std::atomic<bool>* cancel, const std::wstring& output_path) {
  ShellResult result;
  Stopwatch watch;
  if (timeout_s < 1) timeout_s = 1;
  if (timeout_s > 86400) timeout_s = 86400;
  EnsureDirectory(PathDirName(output_path));

  std::wstring script_path = output_path.empty() ? PathJoin(Utf8ToWide(GetEnvUtf8(L"TEMP")), L"feather-command.cmd")
                                                 : output_path + L".cmd";
  std::string script = "@echo off\r\n" + command + "\r\n";
  if (!WriteFileDirect(script_path, ConsoleEncode(script))) {
    result.error = "could not write the command script";
    return result;
  }

  std::wstring command_line = L"\"" + ComSpec() + L"\" /d /s /c \"\"" + script_path + L"\"\"";
  std::vector<wchar_t> mutable_command(command_line.begin(), command_line.end());
  mutable_command.push_back(L'\0');

  SECURITY_ATTRIBUTES security;
  security.nLength = sizeof(security);
  security.lpSecurityDescriptor = nullptr;
  security.bInheritHandle = TRUE;

  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
    result.error = "could not create the output pipe: " + Win32ErrorMessage(GetLastError());
    return result;
  }
  SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

  STARTUPINFOW startup;
  std::memset(&startup, 0, sizeof(startup));
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  startup.wShowWindow = SW_HIDE;
  startup.hStdInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING,
                                 0, nullptr);
  startup.hStdOutput = write_pipe;
  startup.hStdError = write_pipe;

  PROCESS_INFORMATION process;
  std::memset(&process, 0, sizeof(process));
  DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
  std::wstring workdir = cwd.empty() ? std::wstring() : cwd;
  BOOL started = CreateProcessW(nullptr, mutable_command.data(), nullptr, nullptr, TRUE, flags,
                                nullptr, workdir.empty() ? nullptr : workdir.c_str(), &startup, &process);
  if (!started) {
    result.error = "could not start cmd.exe: " + Win32ErrorMessage(GetLastError());
    if (startup.hStdInput) CloseHandle(startup.hStdInput);
    CloseHandle(read_pipe);
    CloseHandle(write_pipe);
    DeleteFileW(script_path.c_str());
    return result;
  }
  if (startup.hStdInput) CloseHandle(startup.hStdInput);
  CloseHandle(write_pipe);

  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  if (job) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    std::memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    if (!AssignProcessToJobObject(job, process.hProcess)) {
      CloseHandle(job);
      job = nullptr;
    }
  }
  {
    CriticalLock lock(mutex_);
    job_ = job;
    process_ = process.hProcess;
    running_ = true;
  }
  EnsureDirectory(PathDirName(output_path));
  std::FILE* file = output_path.empty() ? nullptr : _wfopen(output_path.c_str(), L"wb");
  if (file) {
    std::string prefix = "$ " + command + "\r\n";
    std::fwrite(prefix.data(), 1, prefix.size(), file);
    std::fflush(file);
  }
  ResumeThread(process.hThread);
  CloseHandle(process.hThread);

  std::string raw;
  raw.reserve(16384);
  const std::size_t cap = 8 * 1024 * 1024;
  bool capped = false;
  bool done = false;
  bool timed_out = false;
  bool cancelled = false;
  DWORD start = GetTickCount();
  while (!done) {
    DrainPipe(read_pipe, &raw, file, &capped, cap);
    DWORD wait = WaitForSingleObject(process.hProcess, 25);
    if (wait == WAIT_OBJECT_0) {
      done = true;
      break;
    }
    if (cancel && cancel->load()) {
      cancelled = true;
      break;
    }
    DWORD elapsed = GetTickCount() - start;
    if (elapsed >= static_cast<DWORD>(timeout_s) * 1000) {
      timed_out = true;
      break;
    }
  }
  if (!done) {
    if (job) {
      TerminateJobObject(job, 1);
    } else {
      TerminateProcess(process.hProcess, 1);
    }
    WaitForSingleObject(process.hProcess, 5000);
  }
  // Let the pipe drain after the process tree is gone.
  for (int i = 0; i < 20; ++i) {
    DrainPipe(read_pipe, &raw, file, &capped, cap);
    Sleep(10);
  }

  DWORD exit_code = 0;
  GetExitCodeProcess(process.hProcess, &exit_code);
  if (file) {
    if (capped) {
      std::string note = "\r\n…[output exceeded 8 MB in memory; the full text is in the file]…\r\n";
      std::fwrite(note.data(), 1, note.size(), file);
    }
    std::fclose(file);
  }
  {
    CriticalLock lock(mutex_);
    if (job_) {
      job_ = nullptr;
    }
    process_ = nullptr;
    running_ = false;
  }
  CloseHandle(read_pipe);
  CloseHandle(process.hProcess);
  if (job) CloseHandle(job);

  result.launched = true;
  result.exit_code = static_cast<int>(exit_code);
  result.killed = timed_out;
  result.cancelled = cancelled;
  result.duration_s = watch.ElapsedSeconds();
  std::string text = ToUtf8FromConsole(raw);
  if (capped) text += "\n[output truncated in memory; see " + WideToUtf8(output_path) + "]";
  result.output = text;
  return result;
}

void ShellRunner::Cancel() {
  CriticalLock lock(mutex_);
  if (!running_) return;
  if (job_) {
    TerminateJobObject(static_cast<HANDLE>(job_), 1);
  } else if (process_) {
    TerminateProcess(static_cast<HANDLE>(process_), 1);
  }
}

bool ShellRunner::IsRunning() const {
  CriticalLock lock(mutex_);
  return running_;
}

}  // namespace feather