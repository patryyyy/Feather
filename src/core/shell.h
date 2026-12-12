#pragma once

#include <atomic>
#include <string>

#include "common/winthread.h"

namespace feather {

struct ShellResult {
  int exit_code = -1;
  bool killed = false;
  bool cancelled = false;
  double duration_s = 0.0;
  std::string output;
  std::string error;
  bool launched = false;
};

// Runs one command in a hidden cmd.exe process. A job object owns the process tree so
// Stop() also ends child processes the model started. Output is captured to a file in
// the session's log/outputs directory and returned (UTF-8) to the agent.
class ShellRunner {
 public:
  ShellResult Run(const std::string& command, const std::wstring& cwd, int timeout_s, std::atomic<bool>* cancel,
                  const std::wstring& output_path);
  void Cancel();
  bool IsRunning() const;

 private:
  mutable CriticalSection mutex_;
  void* job_ = nullptr;
  void* process_ = nullptr;
  bool running_ = false;
};

}  // namespace feather