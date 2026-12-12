#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace feather {

struct HttpHeader {
  std::string name;
  std::string value;
};

struct HttpResult {
  int status = 0;
  std::string body;
  std::string content_type;
  std::string error;
  bool network_error = false;
  bool cancelled = false;
  double retry_after = -1.0;
};

// A server-sent-events parser. Feed() may call the handler many times.
class SseParser {
 public:
  using Handler = std::function<bool(const std::string& event, const std::string& data)>;

  bool Feed(const char* data, std::size_t size, const Handler& handler);
  bool Flush(const Handler& handler);

 private:
  bool Dispatch(const Handler& handler);

  std::string buffer_;
  std::string event_;
  std::string data_;
  bool has_data_ = false;
};

// WinINet transport (http and https). It streams response bytes through SseParser while the model reply
// is arriving, so the GUI can show text as it is generated. WinINet is used instead of WinHTTP because it
// is present on every Windows XP install; https goes through the Schannel version the system provides.
class HttpClient {
 public:
  HttpResult PostJson(const std::string& url, const std::vector<HttpHeader>& headers, const std::string& body,
                      bool stream, const SseParser::Handler& on_sse, std::atomic<bool>* cancel,
                      int idle_timeout_ms);

  static std::string UrlOrigin(const std::string& url);
};

std::string HttpStatusText(int status);
std::string Win32ErrorMessage(unsigned long code);

}  // namespace feather