#include "core/http.h"

#include <windows.h>
#include <wininet.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <sstream>

#include "common/util.h"

namespace feather {
namespace {

std::wstring UserAgent() { return Utf8ToWide(std::string("Feather/") + FEATHER_VERSION); }

struct UrlParts {
  bool secure = false;
  std::wstring host;
  std::wstring path;
  INTERNET_PORT port = 80;
};

bool CrackUrl(const std::string& url, UrlParts* out, std::string* error) {
  std::size_t scheme = url.find("://");
  if (scheme == std::string::npos) {
    *error = "The API address is not a valid URL.";
    return false;
  }
  std::string name = ToLowerAscii(url.substr(0, scheme));
  if (name != "http" && name != "https") {
    *error = "Only http:// and https:// addresses are supported.";
    return false;
  }
  out->secure = name == "https";
  std::size_t start = scheme + 3;
  std::size_t slash = url.find('/', start);
  std::string authority = slash == std::string::npos ? url.substr(start) : url.substr(start, slash - start);
  out->path = slash == std::string::npos ? std::wstring(L"/") : Utf8ToWide(url.substr(slash));
  if (out->path.empty()) out->path = L"/";

  std::string host = authority;
  std::string port_text;
  if (!authority.empty() && authority[0] == '[') {
    std::size_t bracket = authority.find(']');
    if (bracket == std::string::npos) {
      *error = "The API address has an invalid host.";
      return false;
    }
    host = authority.substr(0, bracket + 1);
    if (bracket + 1 < authority.size() && authority[bracket + 1] == ':') port_text = authority.substr(bracket + 2);
  } else {
    std::size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
      host = authority.substr(0, colon);
      port_text = authority.substr(colon + 1);
    }
  }
  if (host.empty()) {
    *error = "The API address has no host.";
    return false;
  }
  out->host = Utf8ToWide(host);
  out->port = static_cast<INTERNET_PORT>(out->secure ? 443 : 80);
  if (!port_text.empty()) {
    char* end = nullptr;
    long value = std::strtol(port_text.c_str(), &end, 10);
    if (!end || *end != '\0' || value < 1 || value > 65535) {
      *error = "The API address has an invalid port.";
      return false;
    }
    out->port = static_cast<INTERNET_PORT>(value);
  }
  return true;
}

bool IsLoopback(const std::wstring& host) {
  return host == L"127.0.0.1" || host == L"localhost" || host == L"::1" || host == L"[::1]";
}

void SetTimeout(HINTERNET handle, DWORD option, int milliseconds) {
  InternetSetOptionW(handle, option, &milliseconds, sizeof(milliseconds));
}

bool AddRequestHeader(HINTERNET request, const std::string& name, const std::string& value) {
  std::wstring line = Utf8ToWide(name + ": " + value + "\r\n");
  return HttpAddRequestHeadersW(request, line.c_str(), static_cast<DWORD>(-1),
                                HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE) != FALSE;
}

std::string QueryHeaderText(HINTERNET request, DWORD query) {
  DWORD size = 0;
  HttpQueryInfoW(request, query, nullptr, &size, nullptr);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return std::string();
  std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
  if (!HttpQueryInfoW(request, query, &buffer[0], &size, nullptr)) return std::string();
  buffer.resize(size / sizeof(wchar_t));
  return WideToUtf8(buffer);
}

double ParseRetryAfter(HINTERNET request) {
  std::string headers = QueryHeaderText(request, HTTP_QUERY_RAW_HEADERS_CRLF);
  std::size_t at = 0;
  while (at < headers.size()) {
    std::size_t end = headers.find("\r\n", at);
    std::string line = end == std::string::npos ? headers.substr(at) : headers.substr(at, end - at);
    std::string lower = ToLowerAscii(line);
    if (lower.find("retry-after:") == 0) {
      std::string value = Trim(line.substr(std::strlen("retry-after:")));
      char* stop = nullptr;
      double seconds = std::strtod(value.c_str(), &stop);
      if (stop && stop != value.c_str() && seconds >= 0) return seconds;
      return -1.0;
    }
    if (end == std::string::npos) break;
    at = end + 2;
  }
  return -1.0;
}

std::string TransportError(unsigned long code, const UrlParts& parts) {
  // ERROR_INTERNET_SECURE_FAILURE (12175) is not in the Windows 7.1A headers used for the XP build.
  const unsigned long secure_failure = 12175;
  std::string message = Win32ErrorMessage(code);
  if (parts.secure && (code == secure_failure || code == ERROR_INTERNET_INVALID_CA ||
                       code == ERROR_INTERNET_SECURITY_CHANNEL_ERROR)) {
    message = "the HTTPS handshake with " + WideToUtf8(parts.host) + " failed (" + message + ")";
    message +=
        ". A machine can only negotiate the TLS versions its Schannel supports, and Windows XP stops at TLS 1.0; "
        "point the provider at a local gateway over http://, or at an endpoint that still accepts TLS 1.0.";
  }
  return message;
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

  HINTERNET session = InternetOpenW(UserAgent().c_str(),
                                    IsLoopback(parts.host) ? INTERNET_OPEN_TYPE_DIRECT : INTERNET_OPEN_TYPE_PRECONFIG,
                                    nullptr, nullptr, 0);
  if (!session) {
    result.network_error = true;
    result.error = Win32ErrorMessage(GetLastError());
    return result;
  }
  SetTimeout(session, INTERNET_OPTION_CONNECT_TIMEOUT, 15000);
  SetTimeout(session, INTERNET_OPTION_SEND_TIMEOUT, 60000);
  SetTimeout(session, INTERNET_OPTION_RECEIVE_TIMEOUT, 5000);

  HINTERNET connection =
      InternetConnectW(session, parts.host.c_str(), parts.port, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
  if (!connection) {
    unsigned long code = GetLastError();
    result.network_error = true;
    result.error = TransportError(code, parts);
    InternetCloseHandle(session);
    return result;
  }

  DWORD flags = INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE |
                INTERNET_FLAG_RELOAD | INTERNET_FLAG_KEEP_CONNECTION;
  if (parts.secure) flags |= INTERNET_FLAG_SECURE;
  const wchar_t* accept_types[] = {stream ? L"text/event-stream" : L"application/json", nullptr};
  HINTERNET request = HttpOpenRequestW(connection, L"POST", parts.path.c_str(), nullptr, nullptr, accept_types, flags,
                                       0);
  if (!request) {
    unsigned long code = GetLastError();
    result.network_error = true;
    result.error = TransportError(code, parts);
    InternetCloseHandle(connection);
    InternetCloseHandle(session);
    return result;
  }

  AddRequestHeader(request, "Content-Type", "application/json");
  AddRequestHeader(request, "Accept", stream ? "text/event-stream" : "application/json");
  AddRequestHeader(request, "Accept-Encoding", "identity");
  AddRequestHeader(request, "Connection", "keep-alive");
  for (const auto& header : headers) AddRequestHeader(request, header.name, header.value);

  BOOL sent = HttpSendRequestW(request, nullptr, 0, const_cast<char*>(body.data()),
                               static_cast<DWORD>(body.size()));
  if (!sent) {
    unsigned long code = GetLastError();
    result.network_error = true;
    result.error = TransportError(code, parts);
    InternetCloseHandle(request);
    InternetCloseHandle(connection);
    InternetCloseHandle(session);
    return result;
  }

  DWORD status_size = sizeof(result.status);
  if (!HttpQueryInfoW(request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &result.status, &status_size,
                      nullptr)) {
    result.status = 0;
  }
  result.content_type = QueryHeaderText(request, HTTP_QUERY_CONTENT_TYPE);
  result.retry_after = ParseRetryAfter(request);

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
    BOOL ok = InternetReadFile(request, buffer, sizeof(buffer), &read);
    if (!ok) {
      DWORD error = GetLastError();
      if (error == ERROR_INTERNET_TIMEOUT) {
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
      result.error = TransportError(error, parts);
      break;
    }
    if (read == 0) break;
    idle_start = GetTickCount();
    if (result.status != 200) {
      result.body.append(buffer, read);
      if (result.body.size() > 128 * 1024 * 1024) {
        result.error = "the response is too large";
        break;
      }
    } else if (stream) {
      if (!parser.Feed(buffer, read, on_sse)) {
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
  if (stream && result.status == 200 && !stream_failure && !result.cancelled && result.error.empty()) {
    parser.Flush(on_sse);
  }
  InternetCloseHandle(request);
  InternetCloseHandle(connection);
  InternetCloseHandle(session);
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
