#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace feather {

std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);
std::string WideToUtf8(const wchar_t* text);

std::string Base64Encode(const std::string& data);
bool Base64Decode(const std::string& text, std::string* out);

std::string Sha256Hex(const std::string& data);

std::string NewId();
std::string RandomHex(std::size_t bytes);

int64_t NowUnix();
std::string FormatLocalTime(int64_t unix_seconds, const wchar_t* format = L"%Y-%m-%d %H:%M");
std::string FormatDuration(double seconds);
std::string FormatMoney(double usd, bool known);

std::string Trim(const std::string& text);
bool StartsWith(const std::string& text, const std::string& prefix);
bool EndsWith(const std::string& text, const std::string& suffix);
std::string ToLowerAscii(const std::string& text);
std::vector<std::string> SplitLines(const std::string& text);
std::string TruncateMiddle(const std::string& text, std::size_t limit, const std::string& where);
std::string FirstLine(const std::string& text, std::size_t limit);
std::string ReplaceAll(std::string text, const std::string& from, const std::string& to);

std::wstring PathJoin(const std::wstring& a, const std::wstring& b);
std::wstring PathFileName(const std::wstring& path);
std::wstring PathDirName(const std::wstring& path);
bool PathExists(const std::wstring& path);
bool IsDirectory(const std::wstring& path);
bool EnsureDirectory(const std::wstring& path);
bool ReadFile(const std::wstring& path, std::string* out);
bool WriteFileAtomic(const std::wstring& path, const std::string& data);
bool WriteFileDirect(const std::wstring& path, const std::string& data);
bool AppendFile(const std::wstring& path, const std::string& data);
std::vector<std::wstring> ListDirectories(const std::wstring& path);
std::string GetEnvUtf8(const wchar_t* name);
bool SetEnvUtf8(const wchar_t* name, const std::string& value);

std::string JsonEscape(const std::string& text);

// A simple wall-clock stopwatch that works on Windows XP (GetTickCount is 32-bit).
class Stopwatch {
 public:
  Stopwatch();
  double ElapsedSeconds() const;

 private:
  int64_t start_ms_ = 0;
};

}  // namespace feather