#include "core/providers.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <sstream>

#include "common/util.h"
#include "core/http.h"

namespace feather {
namespace {

const char* kCmdDescription =
    "Run a command line with cmd.exe (/d /s /c) as the current user; it starts in the current workspace folder. Use "
    "Windows cmd syntax: dir, type, echo with > and >>, copy, findstr. There is no cat, ls, pwd, grep or heredoc. "
    "Returns combined stdout+stderr and the exit code; the process tree is killed after timeout_s seconds (default "
    "from config.json). For a job that should keep running, start it detached and log to a file: start /b CMD > LOG "
    "2>&1, then read LOG later.";

std::string AsString(const Json& value, const std::string& fallback = "") {
  return value.is_string() ? value.as_string() : fallback;
}

Json ParseObject(const std::string& text) {
  Json value = Json::Parse(text, nullptr);
  return value.is_object() ? value : Json::Object();
}

std::vector<HttpHeader> AuthHeaders(const Config& config, const std::string& key, bool anthropic) {
  std::vector<HttpHeader> headers;
  if (!key.empty()) {
    if (anthropic) {
      headers.push_back({"x-api-key", key});
      headers.push_back({"anthropic-version", "2023-06-01"});
    } else {
      headers.push_back({"Authorization", "Bearer " + key});
    }
  }
  if (!anthropic && config.prompt_cache_key) {
    headers.push_back({"session_id", std::string()});
  }
  return headers;
}

bool NonRetryableCode(const std::string& code) {
  static const char* codes[] = {
      "subscription_sharing_usage_limit_exceeded", "subscription_sharing_user_not_eligible",
      "subscription_sharing_unsupported_capability", "subscription_sharing_route_not_supported",
      "subscription_sharing_invalid_user", "chatpass_v2_scope_not_authorized",
      "chatpass_v2_invalid_authorization_context", "insufficient_quota", "quota_exceeded", "usage_limit_reached",
      "billing_hard_limit_reached", "invalid_api_key", "authentication_error", "permission_error",
      "invalid_request_error", "context_length_exceeded", "model_not_found", "content_policy_violation"};
  for (const char* item : codes) {
    if (ToLowerAscii(code) == item) return true;
  }
  return false;
}

void FillUsageFromResponses(const Json& usage, Usage* out) {
  if (!usage.is_object()) return;
  out->input_tokens = usage["input_tokens"].as_int64(0);
  out->cached_tokens = usage["input_tokens_details"]["cached_tokens"].as_int64(0);
  out->cache_write_tokens = usage["input_tokens_details"]["cache_write_tokens"].as_int64(0);
  out->output_tokens = usage["output_tokens"].as_int64(0);
  out->reasoning_tokens = usage["output_tokens_details"]["reasoning_tokens"].as_int64(0);
  if (usage["cost_usd"].is_number()) {
    out->has_reported_cost = true;
    out->reported_cost = usage["cost_usd"].as_double(0);
  }
}

void FillUsageFromChat(const Json& usage, Usage* out) {
  if (!usage.is_object()) return;
  out->input_tokens = usage["prompt_tokens"].as_int64(0);
  out->cached_tokens = usage["prompt_tokens_details"]["cached_tokens"].as_int64(0);
  if (out->cached_tokens == 0) out->cached_tokens = usage["prompt_cache_hit_tokens"].as_int64(0);
  out->cache_write_tokens = usage["prompt_tokens_details"]["cache_write_tokens"].as_int64(0);
  out->output_tokens = usage["completion_tokens"].as_int64(0);
  out->reasoning_tokens = usage["completion_tokens_details"]["reasoning_tokens"].as_int64(0);
  if (usage["cost"].is_number()) {
    out->has_reported_cost = true;
    out->reported_cost = usage["cost"].as_double(0);
  }
}

Json NormalizePart(const Json& part) {
  std::string type = AsString(part["type"]);
  if (type == "input_text" || type == "output_text") {
    Json out = Json::Object();
    out["type"] = "text";
    out["text"] = part["text"].as_string();
    return out;
  }
  if (type == "image" || type == "image_url" || type == "input_image") {
    Json out = Json::Object();
    out["type"] = "image_url";
    Json image = Json::Object();
    if (type == "image") {
      const Json& source = part["source"];
      if (source["type"].as_string() == "base64") {
        image["url"] = "data:" + source["media_type"].as_string() + ";base64," + source["data"].as_string();
      } else {
        image["url"] = source["url"].as_string();
      }
    } else if (part["image_url"].is_object()) {
      image = part["image_url"];
    } else {
      image["url"] = part["image_url"].as_string();
    }
    out["image_url"] = image;
    return out;
  }
  return part;
}

Json NormalizeContent(const Json& content) {
  if (content.is_string()) return content;
  if (!content.is_array()) return Json("");
  Json out = Json::Array();
  for (const Json& part : content.array_items()) out.push_back(NormalizePart(part));
  return out;
}

std::string PartText(const Json& part) {
  std::string type = AsString(part["type"]);
  if (type == "text" || type == "output_text" || type == "input_text") return part["text"].as_string();
  return std::string();
}

void JoinParts(const Json& content, std::string* out) {
  if (content.is_string()) {
    *out += content.as_string();
  } else if (content.is_array()) {
    for (const Json& part : content.array_items()) *out += PartText(part);
  }
}

std::string ExtractReply(const std::vector<Json>& output) {
  std::string text;
  for (const Json& item : output) {
    if (AsString(item["type"]) == "message" && AsString(item["role"]) == "assistant") {
      JoinParts(item["content"], &text);
    }
  }
  return text;
}

std::string TrimNewlines(const std::string& text) {
  std::size_t start = 0;
  std::size_t end = text.size();
  while (start < end && (text[start] == '\n' || text[start] == '\r' || text[start] == ' ')) ++start;
  while (end > start && (text[end - 1] == '\n' || text[end - 1] == '\r' || text[end - 1] == ' ')) --end;
  return text.substr(start, end - start);
}

// Some DeepSeek-compatible gateways send tool calls as DSML markup inside the message text instead of a
// tool_calls array. Tag names are wrapped in U+FF5C bars, one or two per side depending on the gateway, so the
// markup is located by its DSML marker rather than by an exact tag prefix.
bool ParseDsmlToolCalls(const std::string& content, std::string* cleaned, std::vector<ToolCall>* calls) {
  std::size_t first = content.find("DSML");
  if (first == std::string::npos) return false;
  std::size_t block_start = content.rfind('<', first);
  std::size_t last = content.rfind("DSML");
  std::size_t closing = content.find('>', last);
  if (block_start == std::string::npos || closing == std::string::npos) return false;
  std::string region = content.substr(block_start, closing + 1 - block_start);
  std::size_t search = 0;
  int counter = 0;
  while (true) {
    std::size_t invoke = region.find("invoke name=\"", search);
    if (invoke == std::string::npos) break;
    std::size_t name_start = invoke + std::strlen("invoke name=\"");
    std::size_t name_end = region.find('"', name_start);
    if (name_end == std::string::npos) break;
    std::string name = region.substr(name_start, name_end - name_start);
    std::size_t invoke_end = region.find("invoke>", name_end);
    Json args = Json::Object();
    std::size_t param = name_end;
    while (true) {
      std::size_t parameter = region.find("parameter name=\"", param);
      if (parameter == std::string::npos || (invoke_end != std::string::npos && parameter > invoke_end)) break;
      std::size_t param_start = parameter + std::strlen("parameter name=\"");
      std::size_t param_end = region.find('"', param_start);
      if (param_end == std::string::npos) break;
      std::string param_name = region.substr(param_start, param_end - param_start);
      std::size_t value_open = region.find('>', param_end);
      if (value_open == std::string::npos) break;
      std::size_t value_close = region.find("parameter>", value_open + 1);
      if (value_close == std::string::npos) break;
      // Back up over the closing tag's own name and bars so they do not end up in the value.
      std::size_t tag_start = value_close;
      while (tag_start > value_open + 1 && region[tag_start - 1] != '<') --tag_start;
      if (tag_start > value_open + 1 && region[tag_start - 1] == '<') --tag_start;
      std::string value = TrimNewlines(region.substr(value_open + 1, tag_start - value_open - 1));
      std::size_t string_attr = region.find("string=\"true\"", param_end);
      bool is_string = string_attr != std::string::npos && string_attr < value_open;
      Json parsed = is_string ? Json(value) : Json::Parse(value, nullptr);
      args[param_name] = (!parsed.is_null() || is_string) ? parsed : Json(value);
      param = value_close + std::strlen("parameter>");
    }
    ToolCall call;
    call.call_id = "call_dsml_" + RandomHex(3) + "_" + std::to_string(++counter);
    call.name = name;
    call.arguments = args.dump(-1);
    calls->push_back(call);
    search = invoke + 1;
  }
  if (calls->empty()) return false;
  std::string head = content.substr(0, block_start);
  std::string tail = closing + 1 < content.size() ? content.substr(closing + 1) : std::string();
  *cleaned = TrimNewlines(head + (head.empty() || tail.empty() ? "" : "\n") + tail);
  return true;
}

// Some gateways write the tool call into the message text as tags instead of using the tool_calls array:
//   <tool_call_ID>
//   <function=cmd>
//   <parameter=command>
//   ...
//   </parameter>
//   </function>
//   </tool_call_ID>
bool ParseTaggedToolCalls(const std::string& content, std::string* cleaned, std::vector<ToolCall>* calls) {
  std::size_t open = content.find("<tool_call");
  if (open == std::string::npos) return false;
  std::size_t open_end = content.find('>', open);
  if (open_end == std::string::npos) return false;
  std::string tag = content.substr(open + 1, open_end - open - 1);
  std::string close_tag = "</" + tag + ">";
  std::size_t block_end = content.find(close_tag, open_end + 1);
  if (block_end == std::string::npos) return false;
  std::string region = content.substr(open_end + 1, block_end - open_end - 1);
  std::string id = tag.size() > std::strlen("tool_call_") ? tag.substr(std::strlen("tool_call_")) : std::string();
  std::size_t search = 0;
  int counter = 0;
  while (true) {
    std::size_t function = region.find("<function=", search);
    if (function == std::string::npos) break;
    std::size_t name_start = function + std::strlen("<function=");
    std::size_t name_end = region.find('>', name_start);
    if (name_end == std::string::npos) break;
    std::string name = TrimNewlines(region.substr(name_start, name_end - name_start));
    std::size_t body_end = region.find("</function>", name_end);
    if (body_end == std::string::npos) body_end = region.size();
    Json args = Json::Object();
    std::size_t param = name_end;
    while (true) {
      std::size_t parameter = region.find("<parameter=", param);
      if (parameter == std::string::npos || parameter > body_end) break;
      std::size_t key_start = parameter + std::strlen("<parameter=");
      std::size_t key_end = region.find('>', key_start);
      if (key_end == std::string::npos) break;
      std::string key = TrimNewlines(region.substr(key_start, key_end - key_start));
      std::size_t value_end = region.find("</parameter>", key_end);
      if (value_end == std::string::npos) break;
      args[key] = TrimNewlines(region.substr(key_end + 1, value_end - key_end - 1));
      param = value_end + std::strlen("</parameter>");
    }
    ToolCall call;
    call.call_id = "call_" + (id.empty() ? RandomHex(4) : id) + "_" + std::to_string(++counter);
    call.name = name;
    call.arguments = args.dump(-1);
    calls->push_back(call);
    search = body_end + std::strlen("</function>");
  }
  if (calls->empty()) return false;
  std::size_t after = block_end + close_tag.size();
  std::string head = content.substr(0, open);
  std::string tail = after < content.size() ? content.substr(after) : std::string();
  *cleaned = TrimNewlines(head + (head.empty() || tail.empty() ? "" : "\n") + tail);
  return true;
}

bool OutputRefused(const std::vector<Json>& output) {
  for (const Json& item : output) {
    if (!item["content"].is_array()) continue;
    for (const Json& part : item["content"].array_items()) {
      if (AsString(part["type"]) == "refusal") return true;
    }
  }
  return false;
}

Json ResponsesOutputItem(const Json& item, bool keep_reasoning) {
  std::string type = AsString(item["type"]);
  if (type == "reasoning") {
    if (!keep_reasoning || !item["encrypted_content"].is_string()) return Json();
    Json out = Json::Object();
    for (const char* key : {"type", "id", "summary", "encrypted_content", "content"}) {
      if (item.has(key)) out[key] = item[key];
    }
    return out;
  }
  if (type == "message") {
    Json out = Json::Object();
    out["type"] = "message";
    out["role"] = AsString(item["role"], "assistant");
    if (item.has("id")) out["id"] = item["id"];
    out["content"] = item["content"].is_array() ? item["content"] : Json::Array();
    return out;
  }
  if (type == "function_call") {
    Json out = Json::Object();
    for (const char* key : {"type", "id", "call_id", "name", "arguments"}) {
      if (item.has(key)) out[key] = item[key];
    }
    return out;
  }
  return item;
}

// ---------------------------------------------------------------------------------------------- Responses
class ResponsesProvider : public Provider {
 public:
  std::string Name() const override { return "openai-responses"; }
  std::string ImagePart() const override { return "an input_image part"; }

  Json User(const std::vector<Json>& parts) const override {
    Json out = Json::Object();
    out["type"] = "message";
    out["role"] = "user";
    Json content = Json::Array();
    for (const Json& part : parts) content.push_back(part);
    out["content"] = content;
    return out;
  }

  Json Note(const std::string& text) const override {
    Json out = Json::Object();
    out["type"] = "message";
    out["role"] = "developer";
    Json content = Json::Array();
    Json part = Json::Object();
    part["type"] = "input_text";
    part["text"] = text;
    content.push_back(part);
    out["content"] = content;
    return out;
  }

  Json ToolResult(const std::string& call_id, const std::string& output) const override {
    Json out = Json::Object();
    out["type"] = "function_call_output";
    out["call_id"] = call_id;
    out["output"] = output;
    return out;
  }

  std::vector<ToolCall> OpenCalls(const std::vector<Json>& items) const override {
    std::vector<ToolCall> result;
    std::map<std::string, bool> answered;
    for (const Json& item : items) {
      if (AsString(item["type"]) == "function_call_output") answered[AsString(item["call_id"])] = true;
    }
    for (const Json& item : items) {
      if (AsString(item["type"]) == "function_call" && !answered[AsString(item["call_id"])]) {
        result.push_back({AsString(item["call_id"]), AsString(item["name"]), AsString(item["arguments"], "{}"), ""});
      }
    }
    return result;
  }

  int PairCalls(std::vector<Json>& items, const std::string& text) const override {
    std::map<std::string, bool> have;
    for (const Json& item : items) {
      if (AsString(item["type"]) == "function_call_output") have[AsString(item["call_id"])] = true;
    }
    std::vector<Json> out;
    std::vector<std::string> pending;
    int added = 0;
    auto flush = [&]() {
      for (const std::string& id : pending) {
        Json output = Json::Object();
        output["type"] = "function_call_output";
        output["call_id"] = id;
        output["output"] = text;
        out.push_back(output);
        ++added;
      }
      pending.clear();
    };
    for (const Json& item : items) {
      std::string type = AsString(item["type"]);
      if (!pending.empty() && type != "function_call" && type != "function_call_output") flush();
      out.push_back(item);
      if (type == "function_call" && !have[AsString(item["call_id"])]) pending.push_back(AsString(item["call_id"]));
    }
    flush();
    items.swap(out);
    return added;
  }

  int StripImages(std::vector<Json>& items) const override {
    int removed = 0;
    for (Json& item : items) {
      if (!item["content"].is_array()) continue;
      Json kept = Json::Array();
      for (const Json& part : item["content"].array_items()) {
        if (AsString(part["type"]) == "input_image" || AsString(part["type"]) == "image" ||
            AsString(part["type"]) == "image_url") {
          ++removed;
          Json replacement = Json::Object();
          replacement["type"] = "input_text";
          replacement["text"] = "[harness] an attached image was removed because the API rejected it]";
          kept.push_back(replacement);
        } else {
          kept.push_back(part);
        }
      }
      item["content"] = kept;
    }
    return removed;
  }

  int StripReasoning(std::vector<Json>& items) const override {
    int removed = 0;
    std::vector<Json> kept;
    for (const Json& item : items) {
      if (AsString(item["type"]) == "reasoning") {
        ++removed;
      } else {
        kept.push_back(item);
      }
    }
    items.swap(kept);
    return removed;
  }

  ModelResponse Send(const Config& config, const std::vector<Json>& items, const std::string& prompt,
                     const std::string& api_key, const std::string& session_id, const DeltaSink& sink,
                     std::atomic<bool>* cancel) const override {
    ModelResponse result;
    Json body = Json::Object();
    body["model"] = config.model;
    body["instructions"] = prompt;
    Json input = Json::Array();
    for (const Json& item : items) {
      std::string type = AsString(item["type"]);
      if (type == "reasoning" && !item["encrypted_content"].is_string()) continue;
      Json copy = item;
      if ((type == "message" || type == "reasoning" || type == "function_call") && copy.has("id")) copy.erase("id");
      input.push_back(copy);
    }
    body["input"] = input;
    body["tools"] = ToolSpecs();
    body["parallel_tool_calls"] = config.parallel_tool_calls;
    Json reasoning = Json::Object();
    reasoning["effort"] = config.reasoning_effort.empty() ? "medium" : config.reasoning_effort;
    if (!config.reasoning_summary.empty()) reasoning["summary"] = config.reasoning_summary;
    body["reasoning"] = reasoning;
    body["store"] = false;
    Json include = Json::Array();
    include.push_back("reasoning.encrypted_content");
    body["include"] = include;
    body["stream"] = config.stream;
    if (config.prompt_cache_key && !session_id.empty()) body["prompt_cache_key"] = session_id;
    if (!config.service_tier.empty()) body["service_tier"] = config.service_tier;
    if (config.max_output_tokens > 0) body["max_output_tokens"] = config.max_output_tokens;

    std::vector<HttpHeader> headers;
    if (!api_key.empty()) headers.push_back({"Authorization", "Bearer " + api_key});
    if (config.prompt_cache_key && !session_id.empty()) headers.push_back({"session_id", session_id});

    std::string url = config.api_base;
    while (!url.empty() && url.back() == '/') url.pop_back();
    url += "/responses";

    std::vector<std::pair<int, Json>> streamed;
    std::string stream_error;
    std::string stream_error_code;
    bool completed = false;
    Json final_response;
    std::string text_acc;
    std::string reasoning_acc;
    auto on_sse = [&](const std::string& event, const std::string& data) -> bool {
      if (data == "[DONE]") return true;
      Json chunk = Json::Parse(data, nullptr);
      if (!chunk.is_object()) return true;
      std::string type = AsString(chunk["type"], event);
      if (type == "response.output_item.done" && chunk["item"].is_object()) {
        int index = static_cast<int>(chunk["output_index"].as_int64(static_cast<int64_t>(streamed.size())));
        bool replaced = false;
        for (auto& entry : streamed) {
          if (entry.first == index) {
            entry.second = chunk["item"];
            replaced = true;
            break;
          }
        }
        if (!replaced) streamed.emplace_back(index, chunk["item"]);
      } else if (type == "response.output_text.delta") {
        std::string delta = AsString(chunk["delta"]);
        if (!delta.empty()) {
          text_acc += delta;
          if (sink) sink("text", delta);
        }
      } else if (type == "response.reasoning_summary_text.delta") {
        std::string delta = AsString(chunk["delta"]);
        if (!delta.empty()) {
          reasoning_acc += delta;
          if (sink) sink("reasoning", delta);
        }
      } else if (type == "response.completed" || type == "response.incomplete") {
        final_response = chunk["response"].is_object() ? chunk["response"] : chunk;
        completed = true;
      } else if (type == "response.failed") {
        const Json& error = chunk["response"]["error"];
        stream_error_code = AsString(error["code"]);
        stream_error = AsString(error["message"], data);
        return false;
      } else if (type == "error") {
        const Json& error = chunk["error"];
        stream_error_code = AsString(error["code"], AsString(chunk["code"]));
        stream_error = AsString(error["message"], data);
        return false;
      }
      return true;
    };

    if (config.stream) {
      HttpClient client;
      HttpResult http = client.PostJson(url, headers, body.dump(-1), true, on_sse, cancel,
                                        config.stream_idle_timeout_ms);
      if (http.cancelled) {
        result.cancelled = true;
        return result;
      }
      if (http.network_error) {
        result.network_error = true;
        result.http_status = 0;
        result.error = http.error;
        result.retryable = true;
        return result;
      }
      if (http.status != 200) {
        result.http_status = http.status;
        result.error = ErrorDetail(http.body);
        result.retry_after = http.retry_after;
        result.retryable = http.status == 408 || http.status == 409 || http.status == 429 || http.status >= 500;
        return result;
      }
      if (!stream_error.empty()) {
        result.http_status = 200;
        result.error = StreamFailureText(stream_error_code, stream_error);
        result.retryable = !NonRetryableCode(stream_error_code);
        return result;
      }
      if (!completed) {
        result.http_status = 200;
        result.error = "the stream ended before response.completed";
        result.retryable = true;
        return result;
      }
      std::vector<Json> output;
      if (final_response["output"].is_array()) {
        for (const Json& item : final_response["output"].array_items()) output.push_back(item);
      } else {
        std::sort(streamed.begin(), streamed.end(),
                  [](const std::pair<int, Json>& a, const std::pair<int, Json>& b) { return a.first < b.first; });
        for (const auto& entry : streamed) output.push_back(entry.second);
      }
      if (output.empty() && !text_acc.empty()) {
        Json message = Json::Object();
        message["type"] = "message";
        message["role"] = "assistant";
        Json content = Json::Array();
        Json part = Json::Object();
        part["type"] = "output_text";
        part["text"] = text_acc;
        content.push_back(part);
        message["content"] = content;
        output.push_back(message);
      }
      FillUsageFromResponses(final_response["usage"], &result.usage);
      result.model = AsString(final_response["model"], config.model);
      result.status = AsString(final_response["status"], "completed");
      result.incomplete_details = final_response["incomplete_details"];
      result.refused = final_response["refusal"].is_object() || OutputRefused(output);
      if (result.refused) {
        std::string category = AsString(final_response["refusal"]["category"]);
        result.refusal_detail = category.empty() ? "the model's safety classifier declined this turn"
                                                 : "the model's safety classifier declined this turn (" + category + ")";
      }
      DigestResponses(output, config.keep_reasoning_items, &result);
      if (text_acc.empty()) text_acc = result.reply_text;
      return result;
    }

    HttpClient client;
    HttpResult http = client.PostJson(url, headers, body.dump(-1), false, on_sse, cancel,
                                      config.stream_idle_timeout_ms);
    if (http.cancelled) {
      result.cancelled = true;
      return result;
    }
    if (http.network_error) {
      result.network_error = true;
      result.http_status = 0;
      result.error = http.error;
      result.retryable = true;
      return result;
    }
    if (http.status != 200) {
      result.http_status = http.status;
      result.error = ErrorDetail(http.body);
      result.retry_after = http.retry_after;
      result.retryable = http.status == 408 || http.status == 409 || http.status == 429 || http.status >= 500;
      return result;
    }
    Json response = Json::Parse(http.body, nullptr);
    if (!response.is_object()) {
      result.http_status = 200;
      result.error = "the API returned a reply that could not be read";
      result.retryable = true;
      return result;
    }
    if (!response["error"].is_null()) {
      result.http_status = 200;
      result.error = ErrorDetail(http.body);
      result.retryable = false;
      return result;
    }
    std::vector<Json> output;
    if (response["output"].is_array()) {
      for (const Json& item : response["output"].array_items()) output.push_back(item);
    }
    FillUsageFromResponses(response["usage"], &result.usage);
    result.model = AsString(response["model"], config.model);
    result.status = AsString(response["status"], "completed");
    result.incomplete_details = response["incomplete_details"];
    result.refused = response["refusal"].is_object() || OutputRefused(output);
    if (result.refused) result.refusal_detail = "the model's safety classifier declined this turn";
    DigestResponses(output, config.keep_reasoning_items, &result);
    if (sink) {
      if (!result.reply_text.empty()) sink("text", result.reply_text);
      if (!result.reasoning_text.empty()) sink("reasoning", result.reasoning_text);
    }
    return result;
  }

 private:
  static std::string StreamFailureText(const std::string& code, const std::string& message) {
    std::string text = "the stream failed";
    if (!code.empty()) text += " (" + code + ")";
    if (!message.empty()) text += ": " + message;
    return text;
  }

  static void DigestResponses(const std::vector<Json>& output, bool keep_reasoning, ModelResponse* result) {
    for (const Json& item : output) {
      std::string type = AsString(item["type"]);
      if (type == "reasoning") {
        if (keep_reasoning && item["encrypted_content"].is_string()) {
          result->output_items.push_back(ResponsesOutputItem(item, true));
        }
      } else if (type == "message" && AsString(item["role"]) == "user") {
        result->output_items.push_back(item);
      } else if (type == "message") {
        result->output_items.push_back(ResponsesOutputItem(item, true));
        JoinParts(item["content"], &result->reply_text);
      } else if (type == "function_call") {
        result->output_items.push_back(ResponsesOutputItem(item, true));
        ToolCall call;
        call.call_id = AsString(item["call_id"]);
        call.name = AsString(item["name"]);
        call.arguments = AsString(item["arguments"], "{}");
        result->calls.push_back(call);
      } else {
        result->output_items.push_back(item);
      }
    }
    if (result->reply_text.empty()) {
      for (const Json& item : output) {
        if (AsString(item["type"]) == "message") JoinParts(item["content"], &result->reply_text);
      }
    }
  }
};

// ---------------------------------------------------------------------------------------------- Chat Completions
class ChatProvider : public Provider {
 public:
  std::string Name() const override { return "openai-chat"; }
  std::string ImagePart() const override { return "an image_url part"; }

  Json User(const std::vector<Json>& parts) const override {
    Json out = Json::Object();
    out["role"] = "user";
    bool all_text = true;
    for (const Json& part : parts) {
      if (AsString(part["type"]) != "input_text") all_text = false;
    }
    if (all_text) {
      std::string text;
      for (const Json& part : parts) text += part["text"].as_string();
      out["content"] = text;
      return out;
    }
    Json content = Json::Array();
    for (const Json& part : parts) {
      Json normalized = NormalizePart(part);
      content.push_back(normalized);
    }
    out["content"] = content;
    return out;
  }

  Json Note(const std::string& text) const override {
    Json out = Json::Object();
    out["role"] = "user";
    out["content"] = text;
    return out;
  }

  Json ToolResult(const std::string& call_id, const std::string& output) const override {
    Json out = Json::Object();
    out["role"] = "tool";
    out["tool_call_id"] = call_id;
    out["content"] = output;
    return out;
  }

  std::vector<ToolCall> OpenCalls(const std::vector<Json>& items) const override {
    std::vector<ToolCall> result;
    std::map<std::string, bool> answered;
    for (const Json& item : items) {
      if (AsString(item["role"]) == "tool") answered[AsString(item["tool_call_id"])] = true;
    }
    for (const Json& item : items) {
      if (AsString(item["role"]) != "assistant" || !item["tool_calls"].is_array()) continue;
      for (const Json& call : item["tool_calls"].array_items()) {
        std::string id = AsString(call["id"]);
        if (answered[id]) continue;
        result.push_back({id, AsString(call["function"]["name"]), AsString(call["function"]["arguments"], "{}"), ""});
      }
    }
    return result;
  }

  int PairCalls(std::vector<Json>& items, const std::string& text) const override {
    std::map<std::string, bool> answered;
    for (const Json& item : items) {
      if (AsString(item["role"]) == "tool") answered[AsString(item["tool_call_id"])] = true;
    }
    std::vector<Json> out;
    int added = 0;
    for (const Json& item : items) {
      out.push_back(item);
      if (AsString(item["role"]) != "assistant" || !item["tool_calls"].is_array()) continue;
      for (const Json& call : item["tool_calls"].array_items()) {
        std::string id = AsString(call["id"]);
        if (!answered[id]) {
          Json result = Json::Object();
          result["role"] = "tool";
          result["tool_call_id"] = id;
          result["content"] = text;
          out.push_back(result);
          answered[id] = true;
          ++added;
        }
      }
    }
    items.swap(out);
    return added;
  }

  int StripImages(std::vector<Json>& items) const override {
    int removed = 0;
    for (Json& item : items) {
      if (!item["content"].is_array()) continue;
      Json kept = Json::Array();
      for (const Json& part : item["content"].array_items()) {
        std::string type = AsString(part["type"]);
        if (type == "image_url" || type == "input_image" || type == "image") {
          ++removed;
          Json text = Json::Object();
          text["type"] = "text";
          text["text"] = "[harness] an attached image was removed because the API rejected it]";
          kept.push_back(text);
        } else {
          kept.push_back(part);
        }
      }
      item["content"] = kept;
    }
    return removed;
  }

  int StripReasoning(std::vector<Json>& items) const override {
    int removed = 0;
    for (Json& item : items) {
      for (const char* key : {"reasoning_content", "reasoning", "reasoning_details"}) {
        if (item.has(key)) {
          item.erase(key);
          ++removed;
        }
      }
    }
    return removed;
  }

  ModelResponse Send(const Config& config, const std::vector<Json>& items, const std::string& prompt,
                     const std::string& api_key, const std::string& session_id, const DeltaSink& sink,
                     std::atomic<bool>* cancel) const override {
    (void)session_id;
    ModelResponse result;
    if (config.api_base.empty()) {
      result.http_status = 400;
      result.error = "openai-chat needs api_base, for example https://openrouter.ai/api/v1";
      return result;
    }
    Json body = Json::Object();
    body["model"] = config.model;
    Json messages = Json::Array();
    Json system = Json::Object();
    system["role"] = "system";
    system["content"] = prompt;
    messages.push_back(system);
    for (const Json& original : items) {
      std::string role = AsString(original["role"]);
      if (role == "assistant") {
        Json message = original;
        if (config.keep_reasoning_items) {
          // Keep vendor reasoning fields only when they came back with the assistant message.
        } else {
          for (const char* key : {"reasoning_content", "reasoning", "reasoning_details"}) message.erase(key);
        }
        if (!message["content"].is_string()) message["content"] = NormalizeContent(message["content"]);
        if (message["content"].as_string().empty() && !message["tool_calls"].is_array() &&
            !message["reasoning_content"].is_string()) {
          continue;
        }
        message["content"] = message["content"].is_string() ? message["content"] : TextOfContent(message["content"]);
        messages.push_back(message);
      } else if (role == "tool") {
        Json message = original;
        message["content"] = TextOfContent(message["content"]);
        messages.push_back(message);
      } else {
        Json message = original;
        if (message.has("type")) message.erase("type");
        message["content"] = NormalizeContent(message["content"]);
        messages.push_back(message);
      }
    }
    body["messages"] = messages;
    body["tools"] = ChatTools();
    body["stream"] = config.stream;
    if (config.stream) {
      Json options = Json::Object();
      options["include_usage"] = true;
      body["stream_options"] = options;
    }
    if (config.max_output_tokens > 0) {
      std::string model = ToLowerAscii(config.model);
      if (StartsWith(model, "o1") || StartsWith(model, "o3") || StartsWith(model, "o4") ||
          StartsWith(model, "gpt-5") || StartsWith(model, "gpt-6")) {
        body["max_completion_tokens"] = config.max_output_tokens;
      } else {
        body["max_tokens"] = config.max_output_tokens;
      }
    }
    std::string effort = ToLowerAscii(config.reasoning_effort);
    if (!effort.empty()) {
      if (effort == "off") effort = "none";
      body["reasoning_effort"] = effort;
    }

    std::vector<HttpHeader> headers;
    if (!api_key.empty()) headers.push_back({"Authorization", "Bearer " + api_key});
    std::string url = config.api_base;
    while (!url.empty() && url.back() == '/') url.pop_back();
    url += "/chat/completions";

    std::string content_acc;
    std::string reasoning_acc;
    std::string model_name;
    std::string finish_reason;
    bool refused = false;
    bool done = false;
    bool failure = false;
    std::string stream_error;
    Json usage;
    std::map<int, Json> calls;
    auto on_sse = [&](const std::string&, const std::string& data) -> bool {
      if (data == "[DONE]") {
        done = true;
        return true;
      }
      Json chunk = Json::Parse(data, nullptr);
      if (!chunk.is_object()) return true;
      if (chunk["error"].is_object() || chunk["error"].is_string()) {
        stream_error = ErrorDetail(data);
        failure = true;
        return false;
      }
      if (chunk["model"].is_string()) model_name = chunk["model"].as_string();
      if (chunk["usage"].is_object()) usage = chunk["usage"];
      for (const Json& choice : chunk["choices"].array_items()) {
        const Json& delta = choice["delta"];
        if (!delta["refusal"].is_null() && (delta["refusal"].is_object() || !AsString(delta["refusal"]).empty())) {
          refused = true;
        }
        if (delta["content"].is_string()) {
          std::string piece = delta["content"].as_string();
          content_acc += piece;
          bool markup = content_acc.find("DSML") != std::string::npos ||
                        content_acc.find("<tool_call") != std::string::npos;
          if (sink && !markup) sink("text", piece);
        }
        if (delta["reasoning_content"].is_string() || delta["reasoning"].is_string()) {
          std::string piece = AsString(delta["reasoning_content"], AsString(delta["reasoning"]));
          reasoning_acc += piece;
          if (sink) sink("reasoning", piece);
        }
        if (delta["tool_calls"].is_array()) {
          for (const Json& tc : delta["tool_calls"].array_items()) {
            int index = static_cast<int>(tc["index"].as_int64(calls.size()));
            Json call = calls[index];
            if (!call.is_object()) {
              call = Json::Object();
              call["id"] = "";
              call["type"] = "function";
              call["function"] = Json::Object();
              call["function"]["name"] = "";
              call["function"]["arguments"] = "";
            }
            if (tc["id"].is_string()) call["id"] = tc["id"];
            const Json& fn = tc["function"];
            if (fn["name"].is_string()) call["function"]["name"] = call["function"]["name"].as_string() + fn["name"].as_string();
            if (fn["arguments"].is_string()) {
              call["function"]["arguments"] = call["function"]["arguments"].as_string() + fn["arguments"].as_string();
            }
            calls[index] = call;
          }
        }
        if (choice["finish_reason"].is_string()) {
          std::string reason = choice["finish_reason"].as_string();
          if (!reason.empty()) finish_reason = reason;
        }
      }
      return true;
    };

    HttpClient client;
    HttpResult http = client.PostJson(url, headers, body.dump(-1), config.stream, on_sse, cancel,
                                      config.stream_idle_timeout_ms);
    if (http.cancelled) {
      result.cancelled = true;
      return result;
    }
    if (http.network_error) {
      result.network_error = true;
      result.http_status = 0;
      result.error = http.error;
      result.retryable = true;
      return result;
    }
    if (http.status != 200) {
      result.http_status = http.status;
      result.error = ErrorDetail(http.body);
      result.retry_after = http.retry_after;
      result.retryable = http.status == 408 || http.status == 409 || http.status == 429 || http.status >= 500;
      return result;
    }
    if (failure) {
      result.http_status = 200;
      result.error = stream_error;
      result.retryable = true;
      return result;
    }

    Json message = Json::Object();
    if (config.stream) {
      if (!done && finish_reason.empty()) {
        result.http_status = 200;
        result.error = "the stream ended before its final chunk";
        result.retryable = true;
        return result;
      }
      message["role"] = "assistant";
      if (!content_acc.empty() || calls.empty()) message["content"] = content_acc;
      if (!reasoning_acc.empty()) message["reasoning_content"] = reasoning_acc;
      if (!calls.empty()) {
        Json list = Json::Array();
        int number = 0;
        for (const auto& entry : calls) {
          Json call = entry.second;
          if (AsString(call["id"]).empty()) call["id"] = "call_" + std::to_string(number);
          list.push_back(call);
          ++number;
        }
        message["tool_calls"] = list;
      }
      FillUsageFromChat(usage, &result.usage);
    } else {
      Json response = Json::Parse(http.body, nullptr);
      if (!response.is_object() || !response["error"].is_null()) {
        result.http_status = 200;
        result.error = ErrorDetail(http.body);
        result.retryable = false;
        return result;
      }
      const Json& choice = response["choices"][0];
      const Json& msg = choice["message"];
      if (!msg["refusal"].is_null()) refused = true;
      message = msg.is_object() ? msg : Json::Object();
      if (!message["content"].is_string()) message["content"] = TextOfContent(message["content"]);
      if (!message["tool_calls"].is_array()) message.erase("tool_calls");
      finish_reason = AsString(choice["finish_reason"], finish_reason);
      FillUsageFromChat(response["usage"], &result.usage);
      model_name = AsString(response["model"], model_name);
    }
    if (message["content"].is_string() && !message["tool_calls"].is_array()) {
      const std::string text = message["content"].as_string();
      std::vector<ToolCall> inline_calls;
      std::string cleaned;
      if (ParseTaggedToolCalls(text, &cleaned, &inline_calls) || ParseDsmlToolCalls(text, &cleaned, &inline_calls)) {
        message["content"] = cleaned;
        if (config.stream) content_acc = cleaned;
        Json list = Json::Array();
        for (const ToolCall& call : inline_calls) {
          Json item = Json::Object();
          item["id"] = call.call_id;
          item["type"] = "function";
          Json function = Json::Object();
          function["name"] = call.name;
          function["arguments"] = call.arguments;
          item["function"] = function;
          list.push_back(item);
        }
        message["tool_calls"] = list;
      }
    }
    if (!config.stream && sink) {
      if (message["content"].is_string()) sink("text", message["content"].as_string());
      if (message["reasoning_content"].is_string()) sink("reasoning", message["reasoning_content"].as_string());
    }
    result.model = model_name.empty() ? config.model : model_name;
    result.status = finish_reason == "length" ? "incomplete" : "completed";
    if (finish_reason == "length") {
      result.incomplete_details = Json::Object();
      result.incomplete_details["reason"] = "length";
    }
    result.refused = refused || finish_reason == "content_filter";
    if (message.is_object() && !message.empty()) {
      result.output_items.push_back(message);
      JoinParts(message["content"], &result.reply_text);
      if (message["tool_calls"].is_array()) {
        for (const Json& call : message["tool_calls"].array_items()) {
          ToolCall tool;
          tool.call_id = AsString(call["id"]);
          tool.name = AsString(call["function"]["name"]);
          tool.arguments = AsString(call["function"]["arguments"], "{}");
          result.calls.push_back(tool);
        }
      }
    }
    if (result.reply_text.empty() && !content_acc.empty()) result.reply_text = content_acc;
    return result;
  }

 private:
  static Json ChatTools() {
    Json out = Json::Array();
    const Json specs = ToolSpecs();
    for (const Json& tool : specs.array_items()) {
      Json item = Json::Object();
      item["type"] = "function";
      Json function = Json::Object();
      function["name"] = tool["name"];
      function["description"] = tool["description"];
      function["parameters"] = tool["parameters"];
      item["function"] = function;
      out.push_back(item);
    }
    return out;
  }
};

// ---------------------------------------------------------------------------------------------- Anthropic Messages
class AnthropicProvider : public Provider {
 public:
  std::string Name() const override { return "anthropic"; }
  std::string ImagePart() const override { return "an image block"; }

  Json User(const std::vector<Json>& parts) const override {
    Json out = Json::Object();
    out["role"] = "user";
    Json content = Json::Array();
    for (const Json& part : parts) {
      if (AsString(part["type"]) == "input_image") {
        std::string url = AsString(part["image_url"]);
        std::size_t marker = url.find(";base64,");
        if (!url.empty() && url.find("data:") == 0 && marker != std::string::npos) {
          std::string media = url.substr(5, marker - 5);
          Json image = Json::Object();
          image["type"] = "image";
          Json source = Json::Object();
          source["type"] = "base64";
          source["media_type"] = media;
          source["data"] = url.substr(marker + 8);
          image["source"] = source;
          content.push_back(image);
          continue;
        }
      }
      Json text = Json::Object();
      text["type"] = "text";
      text["text"] = AsString(part["text"]);
      content.push_back(text);
    }
    out["content"] = content;
    return out;
  }

  Json Note(const std::string& text) const override {
    Json block = Json::Object();
    block["type"] = "text";
    block["text"] = text;
    Json content = Json::Array();
    content.push_back(block);
    Json out = Json::Object();
    out["role"] = "user";
    out["content"] = content;
    return out;
  }

  Json ToolResult(const std::string& call_id, const std::string& output) const override {
    Json block = Json::Object();
    block["type"] = "tool_result";
    block["tool_use_id"] = call_id;
    block["content"] = output;
    Json content = Json::Array();
    content.push_back(block);
    Json out = Json::Object();
    out["role"] = "user";
    out["content"] = content;
    return out;
  }

  std::vector<ToolCall> OpenCalls(const std::vector<Json>& items) const override {
    std::map<std::string, bool> answered;
    for (const Json& item : items) {
      if (AsString(item["role"]) != "user" || !item["content"].is_array()) continue;
      for (const Json& block : item["content"].array_items()) {
        if (AsString(block["type"]) == "tool_result") answered[AsString(block["tool_use_id"])] = true;
      }
    }
    std::vector<ToolCall> result;
    for (const Json& item : items) {
      if (AsString(item["role"]) != "assistant" || !item["content"].is_array()) continue;
      for (const Json& block : item["content"].array_items()) {
        if (AsString(block["type"]) != "tool_use" || answered[AsString(block["id"])]) continue;
        std::string args = block["input"].is_object() ? block["input"].dump(-1) : "{}";
        result.push_back({AsString(block["id"]), AsString(block["name"]), args, ""});
      }
    }
    return result;
  }

  int PairCalls(std::vector<Json>& items, const std::string& text) const override {
    std::map<std::string, bool> answered;
    for (const Json& item : items) {
      if (AsString(item["role"]) != "user" || !item["content"].is_array()) continue;
      for (const Json& block : item["content"].array_items()) {
        if (AsString(block["type"]) == "tool_result") answered[AsString(block["tool_use_id"])] = true;
      }
    }
    std::vector<Json> out;
    int added = 0;
    for (const Json& item : items) {
      out.push_back(item);
      if (AsString(item["role"]) != "assistant" || !item["content"].is_array()) continue;
      Json results = Json::Array();
      for (const Json& block : item["content"].array_items()) {
        if (AsString(block["type"]) == "tool_use" && !answered[AsString(block["id"])]) {
          Json result = Json::Object();
          result["type"] = "tool_result";
          result["tool_use_id"] = block["id"];
          result["content"] = text;
          result["is_error"] = true;
          results.push_back(result);
          answered[AsString(block["id"])] = true;
          ++added;
        }
      }
      if (!results.empty()) {
        Json message = Json::Object();
        message["role"] = "user";
        message["content"] = results;
        out.push_back(message);
      }
    }
    items.swap(out);
    return added;
  }

  int StripImages(std::vector<Json>& items) const override {
    int removed = 0;
    for (Json& item : items) {
      if (!item["content"].is_array()) continue;
      Json kept = Json::Array();
      for (const Json& block : item["content"].array_items()) {
        if (AsString(block["type"]) == "image") {
          ++removed;
          Json text = Json::Object();
          text["type"] = "text";
          text["text"] = "[harness] an attached image was removed because the API rejected it]";
          kept.push_back(text);
        } else {
          kept.push_back(block);
        }
      }
      item["content"] = kept;
    }
    return removed;
  }

  int StripReasoning(std::vector<Json>& items) const override {
    int removed = 0;
    for (Json& item : items) {
      if (AsString(item["role"]) != "assistant" || !item["content"].is_array()) continue;
      Json kept = Json::Array();
      for (const Json& block : item["content"].array_items()) {
        std::string type = AsString(block["type"]);
        if (type == "thinking" || type == "redacted_thinking") {
          ++removed;
        } else {
          kept.push_back(block);
        }
      }
      item["content"] = kept;
    }
    return removed;
  }

  ModelResponse Send(const Config& config, const std::vector<Json>& items, const std::string& prompt,
                     const std::string& api_key, const std::string&, const DeltaSink& sink,
                     std::atomic<bool>* cancel) const override {
    ModelResponse result;
    if (api_key.empty()) {
      result.http_status = 401;
      result.error = "Anthropic needs an API key; set " + config.api_key_env + " or save one in Settings";
      return result;
    }
    Json body = Json::Object();
    body["model"] = config.model;
    body["max_tokens"] = config.max_output_tokens > 0 ? config.max_output_tokens : 64000;
    body["system"] = prompt;
    body["messages"] = BuildMessages(items);
    body["tools"] = AnthropicTools();
    Json cache = Json::Object();
    cache["type"] = "ephemeral";
    body["cache_control"] = cache;
    body["stream"] = true;
    std::string effort = ToLowerAscii(config.reasoning_effort);
    if (effort == "none" || effort == "off") {
      Json thinking = Json::Object();
      thinking["type"] = "disabled";
      body["thinking"] = thinking;
    } else {
      Json thinking = Json::Object();
      thinking["type"] = "adaptive";
      if (!config.reasoning_summary.empty()) thinking["display"] = "summarized";
      body["thinking"] = thinking;
      Json output_config = Json::Object();
      output_config["effort"] = effort.empty() ? "medium" : effort;
      body["output_config"] = output_config;
    }
    if (!config.parallel_tool_calls) {
      Json choice = Json::Object();
      choice["type"] = "auto";
      choice["disable_parallel_tool_use"] = true;
      body["tool_choice"] = choice;
    }

    std::vector<HttpHeader> headers;
    headers.push_back({"x-api-key", api_key});
    headers.push_back({"anthropic-version", "2023-06-01"});
    std::string base = config.api_base;
    if (base.empty() || base.find("api.openai.com") != std::string::npos) base = "https://api.anthropic.com";
    while (!base.empty() && base.back() == '/') base.pop_back();
    std::string url = EndsWith(base, "/v1") ? base + "/messages" : base + "/v1/messages";

    struct Block {
      std::string type;
      std::string text;
      std::string thinking;
      std::string signature;
      std::string id;
      std::string name;
      std::string json;
      bool complete = false;
    };
    std::map<int, Block> blocks;
    std::string stop_reason;
    bool done = false;
    bool failure = false;
    std::string stream_error;
    Json usage;
    std::string model_name;
    auto on_sse = [&](const std::string& event, const std::string& data) -> bool {
      Json chunk = Json::Parse(data, nullptr);
      if (!chunk.is_object()) return true;
      std::string type = AsString(chunk["type"], event);
      if (type == "message_start") {
        const Json& message = chunk["message"];
        model_name = AsString(message["model"], model_name);
        usage = message["usage"];
      } else if (type == "content_block_start") {
        int index = static_cast<int>(chunk["index"].as_int64(0));
        const Json& block = chunk["content_block"];
        Block value;
        value.type = AsString(block["type"]);
        value.id = AsString(block["id"]);
        value.name = AsString(block["name"]);
        if (value.type == "text") value.text = AsString(block["text"]);
        if (value.type == "tool_use" && block["input"].is_object() && !block["input"].empty()) {
          value.json = block["input"].dump(-1);
        }
        blocks[index] = value;
      } else if (type == "content_block_delta") {
        int index = static_cast<int>(chunk["index"].as_int64(0));
        const Json& delta = chunk["delta"];
        std::string delta_type = AsString(delta["type"]);
        Block& block = blocks[index];
        if (delta_type == "text_delta") {
          std::string text = AsString(delta["text"]);
          block.text += text;
          if (sink) sink("text", text);
        } else if (delta_type == "thinking_delta") {
          std::string text = AsString(delta["thinking"]);
          block.thinking += text;
          if (sink) sink("reasoning", text);
        } else if (delta_type == "signature_delta") {
          block.signature += AsString(delta["signature"]);
        } else if (delta_type == "input_json_delta") {
          block.json += AsString(delta["partial_json"]);
        }
      } else if (type == "content_block_stop") {
        int index = static_cast<int>(chunk["index"].as_int64(0));
        blocks[index].complete = true;
      } else if (type == "message_delta") {
        const Json& delta = chunk["delta"];
        if (delta["stop_reason"].is_string()) stop_reason = delta["stop_reason"].as_string();
        if (chunk["usage"].is_object()) {
          Json merged = usage.is_object() ? usage : Json::Object();
          for (const auto& item : chunk["usage"].object_items()) merged[item.first] = item.second;
          usage = merged;
        }
      } else if (type == "message_stop") {
        done = true;
      } else if (type == "error") {
        failure = true;
        stream_error = ErrorDetail(data);
        return false;
      }
      return true;
    };

    HttpClient client;
    HttpResult http = client.PostJson(url, headers, body.dump(-1), true, on_sse, cancel,
                                      config.stream_idle_timeout_ms);
    if (http.cancelled) {
      result.cancelled = true;
      return result;
    }
    if (http.network_error) {
      result.network_error = true;
      result.http_status = 0;
      result.error = http.error;
      result.retryable = true;
      return result;
    }
    if (http.status != 200) {
      result.http_status = http.status;
      result.error = ErrorDetail(http.body);
      result.retry_after = http.retry_after;
      result.retryable = http.status == 408 || http.status == 409 || http.status == 429 || http.status >= 500;
      return result;
    }
    if (failure) {
      result.http_status = 200;
      result.error = stream_error;
      result.retryable = true;
      return result;
    }
    if (!done && stop_reason.empty()) {
      result.http_status = 200;
      result.error = "the stream ended before message_stop";
      result.retryable = true;
      return result;
    }

    Json content = Json::Array();
    for (auto& entry : blocks) {
      Block& block = entry.second;
      if (block.type == "text" && !block.text.empty()) {
        Json item = Json::Object();
        item["type"] = "text";
        item["text"] = block.text;
        content.push_back(item);
      } else if (block.type == "thinking") {
        Json item = Json::Object();
        item["type"] = "thinking";
        item["thinking"] = block.thinking;
        if (!block.signature.empty()) item["signature"] = block.signature;
        content.push_back(item);
      } else if (block.type == "redacted_thinking" && !block.text.empty()) {
        Json item = Json::Object();
        item["type"] = "redacted_thinking";
        item["data"] = block.text;
        content.push_back(item);
      } else if (block.type == "tool_use") {
        Json item = Json::Object();
        item["type"] = "tool_use";
        item["id"] = block.id;
        item["name"] = block.name;
        Json input = Json::Parse(block.json, nullptr);
        item["input"] = input.is_object() ? input : Json::Object();
        if (!input.is_object() && !block.json.empty()) item["input_raw"] = block.json;
        content.push_back(item);
      }
    }
    Json assistant = Json::Object();
    assistant["role"] = "assistant";
    assistant["content"] = content;
    result.output_items.push_back(assistant);
    JoinParts(content, &result.reply_text);
    if (content.is_array()) {
      for (const Json& item : content.array_items()) {
        if (AsString(item["type"]) == "tool_use") {
          ToolCall call;
          call.call_id = AsString(item["id"]);
          call.name = AsString(item["name"]);
          call.arguments = item["input"].dump(-1);
          if (item.has("input_raw")) call.invalid = "the response was cut off before this call was complete; it was not run";
          result.calls.push_back(call);
        }
      }
    }
    int64_t input_tokens = usage["input_tokens"].as_int64(0);
    int64_t read = usage["cache_read_input_tokens"].as_int64(0);
    int64_t written = usage["cache_creation_input_tokens"].as_int64(0);
    result.usage.input_tokens = input_tokens + read + written;
    result.usage.cached_tokens = read;
    result.usage.cache_write_tokens = written;
    result.usage.output_tokens = usage["output_tokens"].as_int64(0);
    result.model = model_name.empty() ? config.model : model_name;
    result.status = (stop_reason == "max_tokens" || stop_reason == "model_context_window_exceeded")
                        ? "incomplete"
                        : "completed";
    if (result.status == "incomplete") {
      result.incomplete_details = Json::Object();
      result.incomplete_details["reason"] = stop_reason;
    }
    result.refused = stop_reason == "refusal";
    if (result.refused) result.refusal_detail = "the model declined this turn";
    return result;
  }

 private:
  static Json AnthropicTools() {
    Json out = Json::Array();
    const Json specs = ToolSpecs();
    for (const Json& tool : specs.array_items()) {
      Json item = Json::Object();
      item["name"] = tool["name"];
      item["description"] = tool["description"];
      item["input_schema"] = tool["parameters"];
      out.push_back(item);
    }
    return out;
  }

  static Json BuildMessages(const std::vector<Json>& items) {
    std::vector<Json> cleaned;
    for (const Json& original : items) {
      std::string role = AsString(original["role"]);
      if (role != "user" && role != "assistant" && role != "system") continue;
      Json message = original;
      if (message["content"].is_string()) {
        std::string text = message["content"].as_string();
        if (text.empty()) continue;
        Json block = Json::Object();
        block["type"] = "text";
        block["text"] = text;
        Json content = Json::Array();
        content.push_back(block);
        message["content"] = content;
      } else if (!message["content"].is_array()) {
        continue;
      } else {
        Json kept = Json::Array();
        for (const Json& block : message["content"].array_items()) {
          std::string type = AsString(block["type"]);
          if (type == "thinking" && !block["signature"].is_string()) continue;
          if (type == "redacted_thinking" && !block["data"].is_string()) continue;
          if (type == "text" && AsString(block["text"]).empty()) continue;
          kept.push_back(block);
        }
        if (kept.empty()) continue;
        message["content"] = kept;
      }
      if (role == "system") message["role"] = "user";
      cleaned.push_back(message);
    }
    // Adjacent user messages that are made only of tool results go out together.
    std::vector<Json> out;
    for (const Json& message : cleaned) {
      bool tool_only = false;
      if (AsString(message["role"]) == "user" && message["content"].is_array()) {
        tool_only = true;
        for (const Json& block : message["content"].array_items()) {
          if (AsString(block["type"]) != "tool_result") {
            tool_only = false;
            break;
          }
        }
      }
      if (!out.empty() && tool_only) {
        bool previous_tool_only = false;
        if (AsString(out.back()["role"]) == "user" && out.back()["content"].is_array()) {
          previous_tool_only = true;
          for (const Json& block : out.back()["content"].array_items()) {
            if (AsString(block["type"]) != "tool_result") {
              previous_tool_only = false;
              break;
            }
          }
        }
        if (previous_tool_only) {
          Json merged = out.back();
          Json content = merged["content"];
          for (const Json& block : message["content"].array_items()) content.push_back(block);
          merged["content"] = content;
          out.back() = merged;
          continue;
        }
      }
      out.push_back(message);
    }
    Json result = Json::Array();
    for (const Json& message : out) result.push_back(message);
    return result;
  }
};

}  // namespace

std::string ErrorDetail(const std::string& body) {
  std::string text = Trim(body);
  Json parsed = Json::Parse(text, nullptr);
  if (parsed.is_array() && !parsed.empty()) parsed = parsed[0];
  if (parsed.is_object()) {
    const Json* inner = &parsed["error"];
    if (inner->is_string()) return FirstLine(inner->as_string(), 600);
    if (inner->is_object()) {
      for (const char* key : {"message", "detail", "error_description"}) {
        if (inner->has(key) && (*inner)[key].is_string()) return FirstLine((*inner)[key].as_string(), 600);
      }
    }
    for (const char* key : {"message", "detail"}) {
      if (parsed.has(key) && parsed[key].is_string()) return FirstLine(parsed[key].as_string(), 600);
    }
  }
  std::size_t title = ToLowerAscii(text).find("<title>");
  if (title != std::string::npos) {
    std::size_t end = text.find("</title>", title);
    if (end != std::string::npos) return text.substr(title + 7, end - title - 7);
  }
  if (text.size() > 600) text.resize(600);
  return text.empty() ? "no details" : text;
}

std::string TextOfContent(const Json& content) {
  std::string text;
  JoinParts(content, &text);
  return text;
}

std::string DefaultApiBase(const std::string& provider) {
  if (provider == "anthropic") return "https://api.anthropic.com";
  if (provider == "openai-chat") return "https://api.openai.com/v1";
  return "https://api.openai.com/v1";
}

Provider* MakeProvider(const std::string& name) {
  if (name == "openai-chat") return new ChatProvider();
  if (name == "anthropic") return new AnthropicProvider();
  return new ResponsesProvider();
}

Json ToolSpecs() {
  Json tools = Json::Array();
  Json tool = Json::Object();
  tool["type"] = "function";
  tool["name"] = "cmd";
  tool["description"] = kCmdDescription;
  Json parameters = Json::Object();
  parameters["type"] = "object";
  Json properties = Json::Object();
  Json command = Json::Object();
  command["type"] = "string";
  properties["command"] = command;
  Json timeout = Json::Object();
  timeout["type"] = "integer";
  timeout["description"] = "seconds before the command is killed";
  properties["timeout_s"] = timeout;
  Json description = Json::Object();
  description["type"] = "string";
  description["description"] =
      "Required: a clear, concise description of what this command does, in active voice and in the person's "
      "language. Never use words like 'complex' or 'risk'; just describe what it does. For simple commands keep it "
      "brief; for pipes and obscure flags add enough context to clarify them.";
  properties["description"] = description;
  parameters["properties"] = properties;
  Json required = Json::Array();
  required.push_back("command");
  required.push_back("description");
  parameters["required"] = required;
  parameters["additionalProperties"] = false;
  tool["parameters"] = parameters;
  tools.push_back(tool);
  return tools;
}

}  // namespace feather