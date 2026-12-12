#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "common/json.h"
#include "core/config.h"
#include "core/pricing.h"

namespace feather {

struct ToolCall {
  std::string call_id;
  std::string name;
  std::string arguments;
  std::string invalid;
};

struct ModelResponse {
  int http_status = 200;
  std::string error;
  bool network_error = false;
  bool cancelled = false;
  bool retryable = false;
  bool refused = false;
  std::string refusal_detail;
  double retry_after = -1.0;
  std::string status = "completed";
  Json incomplete_details;
  std::string model;
  Usage usage;
  std::vector<Json> output_items;
  std::vector<ToolCall> calls;
  std::string reply_text;
  std::string reasoning_text;
};

using DeltaSink = std::function<void(const std::string& kind, const std::string& text)>;

class Provider {
 public:
  virtual ~Provider() = default;
  virtual std::string Name() const = 0;
  virtual std::string ImagePart() const = 0;
  virtual Json User(const std::vector<Json>& parts) const = 0;
  virtual Json Note(const std::string& text) const = 0;
  virtual Json ToolResult(const std::string& call_id, const std::string& output) const = 0;
  virtual std::vector<ToolCall> OpenCalls(const std::vector<Json>& items) const = 0;
  virtual int PairCalls(std::vector<Json>& items, const std::string& text) const = 0;
  virtual int StripImages(std::vector<Json>& items) const = 0;
  virtual int StripReasoning(std::vector<Json>& items) const = 0;
  virtual ModelResponse Send(const Config& config, const std::vector<Json>& items, const std::string& prompt,
                             const std::string& api_key, const std::string& session_id, const DeltaSink& sink,
                             std::atomic<bool>* cancel) const = 0;
};

Provider* MakeProvider(const std::string& name);
Json ToolSpecs();

std::string ErrorDetail(const std::string& body);
std::string TextOfContent(const Json& content);
std::string DefaultApiBase(const std::string& provider);

}  // namespace feather