#include "core/http.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <sstream>

#include "common/util.h"

namespace feather {
namespace {

std::string WideToNarrowLocal(const std::wstring& text) { return WideToUtf8(text); }

std::wstring NarrowToWideLocal(const std::string& text) { return Utf8ToWide(text); }

std::wstring WinHttpUserAgent() {
  return Utf8ToWide(std::string("Feather/") + FEATHER_VERSION);
}

struct UrlParts {
  bool secure = false;
  std::wstring host;
  std::wstring path;
  INTERNET_PORT port = 0;
};

bool CrackUrl(const std::string& url, UrlParts* out, std::string* error) {
  std::wstring wide = Utf8ToWide(url);
  URL_COMPONENTS components;
  std::memset(&components, 0, sizeof(components));
  components.dwStructSize = sizeof(components);
  components.dwSchemeLength = static_cast<DWORD>(-1);
  components.dwHostNameLength = static_cast<DWORD>(-1);
  components.dwUrlPathLength = static_cast<DWORD>(-1);
  components.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &components)) {
    *error = "The API address is not a valid URL.";
    return false;
  }
  out->secure = components.nScheme == INTERNET_SCHEME_HTTPS;
  if (components.nScheme != INTERNET_SCHEME_HTTP && components.nScheme != INTERNET_SCHEME_HTTPS) {
    *error = "Only http:// and https:// addresses are supported.";
    return false;
  }
  out->host.assign(components.lpszHostName, components.dwHostNameLength);
  out->path.assign(components.lpszUrlPath, components.dwUrlPathLength);
  if (components.dwExtraInfoLength) {
    out->path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
  }
  if (out->path.empty()) out->path = L"/";
  out->port = components.nPort;
  return true;
}

double ParseRetryAfter(const std::wstring& value) {
  if (value.empty()) return -1.0;
  try {
    return std::stod(WideToUtf8(value));
  } catch (...) {
    return -1.0;
  }
}

void AddHeader(HINTERNET request, const std::string& name, const std::string& value) {
  std::wstring line = Utf8ToWide(name + ": " + value + "\r\n");
  WinHttpAddRequestHeaders(request, line.c_str(), static_cast<DWORD>(-1),
                           WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
}

std::string QueryHeader(HINTERNET request, DWORD query) {
  DWORD size = 0;
  WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size,
                      WINHTTP_NO_HEADER_INDEX);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return std::string();
  std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
  if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, &buffer[0], &size, WINHTTP_NO_HEADER_INDEX)) {
    return std::string();
  }
  buffer.resize(size / sizeof(wchar_t));
  return WideToUtf8(buffer);
}

std::string ReadErrorBody(HINTERNET request, std::atomic<bool>* cancel, int idle_timeout_ms) {
  std::string body;
  char buffer[8192];
  DWORD idle_start = GetTickCount();
  while (true) {
    if (cancel && cancel->load()) return body;
    DWORD read = 0;
    BOOL ok = WinHttpReadData(request, buffer, sizeof(buffer), &read);
    if (!ok) {
      DWORD error = GetLastError();
      if (error == ERROR_WINHTTP_TIMEOUT) {
        if (GetTickCount() - idle_start > static_cast<DWORD>(idle_timeout_ms)) break;
        continue;
      }
      break;
    }
    if (read == 0) break;
    idle_start = GetTickCount();
    body.append(buffer, read);
    if (body.size() > 64 * 1024 * 1024) break;
  }
  return body;
}

}  // namespace

bool SseParser::Feed(const char* data, std::size_t size, const Handler& handler) {
  if (!data || size == 0) return true;
  buffer_.append(data, size);
  if (buffer_.size() > 16 * 1024 * 1024) {
    buffer_.clear();
    return false;
  }
  std::size_t start = 0;
  while (true) {
    std::size_t newline = buffer_.find('\n', start);
    if (newline == std::string::npos) break;
    std::string line = buffer_.substr(start, newline - start);
    start = newline + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) {
      if (has_data_) {
        if (!Dispatch(handler)) {
          buffer_.clear();
          return false;
        }
      }
      event_.clear();
      data_.clear();
      has_data_ = false;
      continue;
    }
    if (line[0] == ':') continue;
    std::size_t colon = line.find(':');
    std::string field = colon == std::string::npos ? line : line.substr(0, colon);
    std::string value = colon == std::string::npos ? std::string() : line.substr(colon + 1);
    if (!value.empty() && value[0] == ' ') value.erase(0, 1);
    if (field == "event") {
      event_ = value;
    } else if (field == "data") {
      if (has_data_) data_.push_back('\n');
      data_ += value;
      has_data_ = true;
    }
  }
  if (start > 0) buffer_.erase(0, start);
  return true;
}

bool SseParser::Flush(const Handler& handler) {
  if (!buffer_.empty()) {
    std::string line;
    std::swap(line, buffer_);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (!line.empty()) {
      std::size_t colon = line.find(':');
      if (colon != std::string::npos) {
        std::string field = line.substr(0, colon);
        std::string value = line.substr(colon + 1);
        if (!value.empty() && value[0] == ' ') value.erase(0, 1);
        if (field == "data") {
          data_ += value;
          has_data_ = true;
        }
      }
    }
  }
  bool ok = true;
  if (has_data_) ok = Dispatch(handler);
  event_.clear();
  data_.clear();
  has_data_ = false;
  return ok;
}

bool SseParser::Dispatch(const Handler& handler) { return handler(event_, data_); }

HttpResult HttpClient::PostJson(const std::string& url, const std::vector<HttpHeader>& headers,
                                const std::string& body, bool stream, const SseParser::Handler& on_sse,
                                std::atomic<bool>* cancel, int idle_timeout_ms) {
  HttpResult result;
  UrlParts parts;
  if (!CrackUrl(url, &parts, &result.error)) return result;

  HINTERNET session = WinHttpOpen(WinHttpUserAgent().c_str(),
                                  (parts.host == L"127.0.0.1" || parts.host == L"localhost" || parts.host == L"::1")
                                      ? WINHTTP_ACCESS_TYPE_NO_PROXY
                                      : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    result.network_error = true;
    result.error = Win32ErrorMessage(GetLastError());
    return result;
  }
  WinHttpSetTimeouts(session, 15000, 15000, 60000, 5000);

  HINTERNET connection = WinHttpConnect(session, parts.host.c_str(), parts.port, 0);
  if (!connection) {
    result.network_error = true;
    result.error = Win32ErrorMessage(GetLastError());
    WinHttpCloseHandle(session);
    return result;
  }

  DWORD flags = parts.secure ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET request = WinHttpOpenRequest(connection, L"POST", parts.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!request) {
    result.network_error = true;
    result.error = Win32ErrorMessage(GetLastError());
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
  }

  AddHeader(request, "Content-Type", "application/json");
  AddHeader(request, "Accept", stream ? "text/event-stream" : "application/json");
  AddHeader(request, "Accept-Encoding", "identity");
  AddHeader(request, "Connection", "keep-alive");
  for (const auto& header : headers) AddHeader(request, header.name, header.value);

  BOOL sent = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                                 static_cast<DWORD>(body.size()), 0);
  if (!sent) {
    result.network_error = true;
    result.error = Win32ErrorMessage(GetLastError());
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
  }
  if (!WinHttpReceiveResponse(request, nullptr)) {
    result.network_error = true;
    result.error = Win32ErrorMessage(GetLastError());
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
  }

  DWORD status_size = sizeof(result.status);
  WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &result.status, &status_size, WINHTTP_NO_HEADER_INDEX);
  result.content_type = QueryHeader(request, WINHTTP_QUERY_CONTENT_TYPE);
  std::wstring retry_raw = Utf8ToWide(QueryHeader(request, WINHTTP_QUERY_RETRY_AFTER));
  if (!retry_raw.empty()) {
    result.retry_after = ParseRetryAfter(retry_raw);
  }

  if (result.status != 200) {
    result.body = ReadErrorBody(request, cancel, idle_timeout_ms);
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
  }

  SseParser parser;
  char buffer[16384];
  DWORD idle_start = GetTickCount();
  bool finished = false;
  bool stream_failure = false;
  while (!finished) {
    if (cancel && cancel->load()) {
      result.cancelled = true;
      result.error = "cancelled";
      break;
    }
    DWORD read = 0;
    BOOL ok = WinHttpReadData(request, buffer, sizeof(buffer), &read);
    if (!ok) {
      DWORD error = GetLastError();
      if (error == ERROR_WINHTTP_TIMEOUT) {
        if (GetTickCount() - idle_start > static_cast<DWORD>(idle_timeout_ms)) {
          result.network_error = true;
          result.error = "the service sent no data for " + std::to_string(idle_timeout_ms / 1000) + " seconds";
          break;
        }
        continue;
      }
      if (cancel && cancel->load()) {
        result.cancelled = true;
        result.error = "cancelled";
        break;
      }
      result.network_error = true;
      result.error = Win32ErrorMessage(error);
      break;
    }
    if (read == 0) break;
    idle_start = GetTickCount();
    if (stream) {
      bool keep_going = parser.Feed(buffer, read, on_sse);
      if (!keep_going) {
        stream_failure = true;
        break;
      }
    } else {
      result.body.append(buffer, read);
      if (result.body.size() > 128 * 1024 * 1024) {
        result.error = "the response is too large";
        break;
      }
    }
  }
  if (stream && !stream_failure && !result.cancelled && result.error.empty()) {
    parser.Flush(on_sse);
  }
  WinHttpCloseHandle(request);
  WinHttpCloseHandle(connection);
  WinHttpCloseHandle(session);
  return result;
}

std::string HttpClient::UrlOrigin(const std::string& url) {
  std::size_t scheme = url.find("://");
  if (scheme == std::string::npos) return std::string();
  std::size_t start = scheme + 3;
  std::size_t slash = url.find('/', start);
  return slash == std::string::npos ? url : url.substr(0, slash);
}

std::string HttpStatusText(int status) {
  switch (status) {
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 402: return "Payment Required";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 422: return "Unprocessable Content";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return std::string();
  }
}

std::string Win32ErrorMessage(unsigned long code) {
  wchar_t* buffer = nullptr;
  DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  std::string message;
  if (length && buffer) {
    message = WideToUtf8(std::wstring(buffer, length));
    LocalFree(buffer);
    while (!message.empty() && (message.back() == '\r' || message.back() == '\n' || message.back() == ' ')) {
      message.pop_back();
    }
  }
  if (message.empty()) message = "Windows error " + std::to_string(code);
  return message;
}

}  // namespace feather