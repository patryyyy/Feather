#include "common/json.h"
#include "common/util.h"

#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <sstream>

namespace feather {
namespace {

constexpr uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t Rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

void Sha256Block(uint32_t state[8], const unsigned char block[64], uint32_t w[64]) {
  for (int i = 0; i < 16; ++i) {
    w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) | (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
           (static_cast<uint32_t>(block[i * 4 + 2]) << 8) | static_cast<uint32_t>(block[i * 4 + 3]);
  }
  for (int i = 16; i < 64; ++i) {
    uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
  uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
  for (int i = 0; i < 64; ++i) {
    uint32_t S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
    uint32_t ch = (e & f) ^ ((~e) & g);
    uint32_t temp1 = h + S1 + ch + K256[i] + w[i];
    uint32_t S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t temp2 = S0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }
  state[0] += a; state[1] += b; state[2] += c; state[3] += d;
  state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

std::wstring GetEnvWide(const wchar_t* name) {
  DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
  if (size == 0) return std::wstring();
  std::wstring value(size, L'\0');
  DWORD written = GetEnvironmentVariableW(name, &value[0], size);
  value.resize(written);
  return value;
}

}  // namespace

std::wstring Utf8ToWide(const std::string& text) {
  if (text.empty()) return std::wstring();
  int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (count <= 0) return std::wstring();
  std::wstring out(static_cast<std::size_t>(count), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], count);
  return out;
}

std::string WideToUtf8(const std::wstring& text) {
  if (text.empty()) return std::string();
  int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  if (count <= 0) return std::string();
  std::string out(static_cast<std::size_t>(count), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], count, nullptr, nullptr);
  return out;
}

std::string WideToUtf8(const wchar_t* text) { return text ? WideToUtf8(std::wstring(text)) : std::string(); }

std::string Base64Encode(const std::string& data) {
  static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((data.size() + 2) / 3 * 4);
  std::size_t i = 0;
  while (i + 2 < data.size()) {
    uint32_t n = (static_cast<unsigned char>(data[i]) << 16) | (static_cast<unsigned char>(data[i + 1]) << 8) |
                 static_cast<unsigned char>(data[i + 2]);
    out.push_back(table[(n >> 18) & 63]);
    out.push_back(table[(n >> 12) & 63]);
    out.push_back(table[(n >> 6) & 63]);
    out.push_back(table[n & 63]);
    i += 3;
  }
  if (i < data.size()) {
    uint32_t n = static_cast<unsigned char>(data[i]) << 16;
    if (i + 1 < data.size()) n |= static_cast<unsigned char>(data[i + 1]) << 8;
    out.push_back(table[(n >> 18) & 63]);
    out.push_back(table[(n >> 12) & 63]);
    out.push_back(i + 1 < data.size() ? table[(n >> 6) & 63] : '=');
    out.push_back('=');
  }
  return out;
}

bool Base64Decode(const std::string& text, std::string* out) {
  auto value = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out->clear();
  int accumulator = 0;
  int bits = 0;
  for (char c : text) {
    if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
    int v = value(c);
    if (v < 0) return false;
    accumulator = (accumulator << 6) | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out->push_back(static_cast<char>((accumulator >> bits) & 0xFF));
    }
  }
  return true;
}

std::string Sha256Hex(const std::string& data) {
  uint32_t state[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint32_t w[64];
  std::size_t offset = 0;
  while (offset + 64 <= data.size()) {
    Sha256Block(state, reinterpret_cast<const unsigned char*>(data.data() + offset), w);
    offset += 64;
  }
  std::string tail = data.substr(offset);
  uint64_t bit_length = static_cast<uint64_t>(data.size()) * 8;
  tail.push_back(static_cast<char>(0x80));
  while (tail.size() % 64 != 56) tail.push_back('\0');
  for (int i = 7; i >= 0; --i) tail.push_back(static_cast<char>((bit_length >> (i * 8)) & 0xFF));
  for (std::size_t i = 0; i < tail.size(); i += 64) {
    Sha256Block(state, reinterpret_cast<const unsigned char*>(tail.data() + i), w);
  }
  char hex[65];
  for (int i = 0; i < 8; ++i) {
    std::snprintf(hex + i * 8, 9, "%08x", state[i]);
  }
  return std::string(hex, 64);
}

std::string RandomHex(std::size_t bytes) {
  std::string data(bytes, '\0');
  HCRYPTPROV provider = 0;
  if (CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
    CryptGenRandom(provider, static_cast<DWORD>(bytes), reinterpret_cast<BYTE*>(&data[0]));
    CryptReleaseContext(provider, 0);
  } else {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    uint64_t seed = static_cast<uint64_t>(counter.QuadPart) ^ static_cast<uint64_t>(GetTickCount());
    for (std::size_t i = 0; i < bytes; ++i) {
      seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
      data[i] = static_cast<char>((seed >> 32) & 0xFF);
    }
  }
  static const char* hex = "0123456789abcdef";
  std::string out;
  out.reserve(bytes * 2);
  for (unsigned char c : data) {
    out.push_back(hex[c >> 4]);
    out.push_back(hex[c & 0xF]);
  }
  return out;
}

std::string NewId() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  char prefix[32];
  std::snprintf(prefix, sizeof(prefix), "%04d%02d%02d-%02d%02d%02d-", st.wYear, st.wMonth, st.wDay, st.wHour,
                st.wMinute, st.wSecond);
  return std::string(prefix) + RandomHex(4);
}

int64_t NowUnix() { return static_cast<int64_t>(std::time(nullptr)); }

std::string FormatLocalTime(int64_t unix_seconds, const wchar_t* format) {
  std::time_t value = static_cast<std::time_t>(unix_seconds);
  std::tm local;
  if (localtime_s(&local, &value) != 0) return std::string();
  wchar_t buffer[128];
  if (wcsftime(buffer, 128, format, &local) == 0) return std::string();
  return WideToUtf8(buffer);
}

std::string FormatDuration(double seconds) {
  if (seconds < 0) seconds = 0;
  char buffer[64];
  if (seconds < 60) {
    std::snprintf(buffer, sizeof(buffer), "%.0fs", seconds);
  } else if (seconds < 3600) {
    std::snprintf(buffer, sizeof(buffer), "%dm %.0fs", static_cast<int>(seconds / 60),
                  seconds - static_cast<int>(seconds / 60) * 60);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%dh %dm", static_cast<int>(seconds / 3600),
                  static_cast<int>((seconds - static_cast<int>(seconds / 3600) * 3600) / 60));
  }
  return buffer;
}

std::string FormatMoney(double usd, bool known) {
  if (!known) return "cost unknown";
  char buffer[64];
  if (usd < 0.01 && usd > 0) {
    std::snprintf(buffer, sizeof(buffer), "$%.4f", usd);
  } else {
    std::snprintf(buffer, sizeof(buffer), "$%.2f", usd);
  }
  return buffer;
}

std::string Trim(const std::string& text) {
  std::size_t begin = 0;
  while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
  std::size_t end = text.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
  return text.substr(begin, end - begin);
}

bool StartsWith(const std::string& text, const std::string& prefix) {
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(const std::string& text, const std::string& suffix) {
  return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string ToLowerAscii(const std::string& text) {
  std::string out = text;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::vector<std::string> SplitLines(const std::string& text) {
  std::vector<std::string> lines;
  std::size_t start = 0;
  while (start <= text.size()) {
    std::size_t end = text.find('\n', start);
    if (end == std::string::npos) {
      lines.push_back(text.substr(start));
      break;
    }
    std::string line = text.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(std::move(line));
    start = end + 1;
  }
  return lines;
}

std::string TruncateMiddle(const std::string& text, std::size_t limit, const std::string& where) {
  if (limit == 0 || text.size() <= limit) return text;
  std::size_t head = limit / 2;
  std::size_t tail = limit - head;
  std::size_t removed = text.size() - head - tail;
  std::ostringstream ss;
  ss << text.substr(0, head) << "\n…[" << removed << " chars truncated";
  if (!where.empty()) ss << "; full output: " << where;
  ss << "]…\n" << text.substr(text.size() - tail);
  return ss.str();
}

std::string FirstLine(const std::string& text, std::size_t limit) {
  std::size_t end = text.find('\n');
  std::string line = text.substr(0, end == std::string::npos ? text.size() : end);
  line = Trim(line);
  if (line.empty() && end != std::string::npos) {
    line = Trim(text.substr(end + 1));
    end = line.find('\n');
    if (end != std::string::npos) line.resize(end);
  }
  if (line.size() > limit) {
    line.resize(limit);
    while (!line.empty() && (static_cast<unsigned char>(line.back()) & 0xC0) == 0x80) line.pop_back();
    line += "…";
  }
  return line;
}

std::string ReplaceAll(std::string text, const std::string& from, const std::string& to) {
  if (from.empty()) return text;
  std::size_t pos = 0;
  while ((pos = text.find(from, pos)) != std::string::npos) {
    text.replace(pos, from.size(), to);
    pos += to.size();
  }
  return text;
}

std::wstring PathJoin(const std::wstring& a, const std::wstring& b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  wchar_t last = a.back();
  if (last == L'\\' || last == L'/') return a + b;
  return a + L"\\" + b;
}

std::wstring PathFileName(const std::wstring& path) {
  std::size_t pos = path.find_last_of(L"\\/");
  return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring PathDirName(const std::wstring& path) {
  std::size_t pos = path.find_last_of(L"\\/");
  return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

bool PathExists(const std::wstring& path) {
  DWORD attrs = GetFileAttributesW(path.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const std::wstring& path) {
  DWORD attrs = GetFileAttributesW(path.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool EnsureDirectory(const std::wstring& path) {
  if (path.empty()) return false;
  if (IsDirectory(path)) return true;
  std::wstring parent = PathDirName(path);
  if (!parent.empty() && parent != path && !IsDirectory(parent)) {
    if (!EnsureDirectory(parent)) return false;
  }
  if (CreateDirectoryW(path.c_str(), nullptr)) return true;
  return GetLastError() == ERROR_ALREADY_EXISTS && IsDirectory(path);
}

bool ReadFile(const std::wstring& path, std::string* out) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  if (!GetFileSizeEx(file, &size)) {
    CloseHandle(file);
    return false;
  }
  if (size.QuadPart > 256 * 1024 * 1024) {
    CloseHandle(file);
    return false;
  }
  out->clear();
  out->resize(static_cast<std::size_t>(size.QuadPart));
  std::size_t offset = 0;
  while (offset < out->size()) {
    DWORD read = 0;
    DWORD want = static_cast<DWORD>(std::min<std::size_t>(out->size() - offset, 1u << 20));
    if (!::ReadFile(file, &(*out)[offset], want, &read, nullptr) || read == 0) {
      CloseHandle(file);
      return false;
    }
    offset += read;
  }
  CloseHandle(file);
  return true;
}

bool WriteFileDirect(const std::wstring& path, const std::string& data) {
  EnsureDirectory(PathDirName(path));
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  std::size_t offset = 0;
  while (offset < data.size()) {
    DWORD written = 0;
    DWORD want = static_cast<DWORD>(std::min<std::size_t>(data.size() - offset, 1u << 20));
    if (!::WriteFile(file, data.data() + offset, want, &written, nullptr) || written == 0) {
      CloseHandle(file);
      return false;
    }
    offset += written;
  }
  FlushFileBuffers(file);
  CloseHandle(file);
  return true;
}

bool WriteFileAtomic(const std::wstring& path, const std::string& data) {
  std::wstring temp = path + L".tmp";
  if (!WriteFileDirect(temp, data)) return false;
  if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  return true;
}

bool AppendFile(const std::wstring& path, const std::string& data) {
  EnsureDirectory(PathDirName(path));
  HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  SetFilePointer(file, 0, nullptr, FILE_END);
  std::size_t offset = 0;
  while (offset < data.size()) {
    DWORD written = 0;
    DWORD want = static_cast<DWORD>(std::min<std::size_t>(data.size() - offset, 1u << 20));
    if (!::WriteFile(file, data.data() + offset, want, &written, nullptr) || written == 0) {
      CloseHandle(file);
      return false;
    }
    offset += written;
  }
  FlushFileBuffers(file);
  CloseHandle(file);
  return true;
}

std::vector<std::wstring> ListDirectories(const std::wstring& path) {
  std::vector<std::wstring> out;
  WIN32_FIND_DATAW data;
  HANDLE find = FindFirstFileW(PathJoin(path, L"*").c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return out;
  do {
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        wcscmp(data.cFileName, L".") != 0 && wcscmp(data.cFileName, L"..") != 0) {
      out.push_back(data.cFileName);
    }
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return out;
}

std::string GetEnvUtf8(const wchar_t* name) { return WideToUtf8(GetEnvWide(name)); }

bool SetEnvUtf8(const wchar_t* name, const std::string& value) {
  return SetEnvironmentVariableW(name, Utf8ToWide(value).c_str()) != FALSE;
}

std::string JsonEscape(const std::string& text) {
  Json value(text);
  std::string dumped = value.dump();
  if (dumped.size() >= 2) return dumped.substr(1, dumped.size() - 2);
  return text;
}

Stopwatch::Stopwatch() {
  LARGE_INTEGER frequency, counter;
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&counter);
  start_ms_ = static_cast<int64_t>(counter.QuadPart * 1000 / (frequency.QuadPart ? frequency.QuadPart : 1));
}

double Stopwatch::ElapsedSeconds() const {
  LARGE_INTEGER frequency, counter;
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&counter);
  int64_t now_ms = static_cast<int64_t>(counter.QuadPart * 1000 / (frequency.QuadPart ? frequency.QuadPart : 1));
  return static_cast<double>(now_ms - start_ms_) / 1000.0;
}

}  // namespace feather