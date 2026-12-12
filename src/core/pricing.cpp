#include "core/pricing.h"

#include <algorithm>
#include <map>

#include "common/util.h"

namespace feather {
namespace {

struct Rate {
  double input = 0;
  double cached = 0;
  double write = 0;
  double output = 0;
  double long_input = 0;
  double long_cached = 0;
  double long_write = 0;
  double long_output = 0;
  int64_t long_above = 272000;
  bool has_long = false;
};

std::map<std::string, Rate>& Table() {
  static std::map<std::string, Rate> table = [] {
    std::map<std::string, Rate> t;
    auto add = [&](const std::string& name, double in, double cached, double write, double out) {
      Rate r;
      r.input = in / 1e6;
      r.cached = cached / 1e6;
      r.write = write / 1e6;
      r.output = out / 1e6;
      t[name] = r;
    };
    auto add_long = [&](const std::string& name, double in, double cached, double write, double out, double lin,
                        double lcached, double lwrite, double lout, int64_t above) {
      add(name, in, cached, write, out);
      Rate& r = t[name];
      r.has_long = true;
      r.long_input = lin / 1e6;
      r.long_cached = lcached / 1e6;
      r.long_write = lwrite / 1e6;
      r.long_output = lout / 1e6;
      r.long_above = above;
    };

    add_long("gpt-6.2-astra", 8, 0.40, 10, 40, 16, 0.80, 20, 60, 272000);
    add_long("gpt-6.2-sol", 2, 0.10, 2.50, 10, 4, 0.20, 5, 15, 272000);
    add_long("gpt-6.1-sol", 2, 0.10, 2.50, 10, 4, 0.20, 5, 15, 272000);
    add_long("gpt-6.1-terra", 1, 0.05, 1.25, 5, 2, 0.10, 2.50, 7.50, 272000);
    add_long("gpt-6-astra", 10, 1, 12.50, 50, 20, 2, 25, 75, 272000);
    add_long("gpt-6-sol", 2, 0.20, 2.50, 10, 4, 0.40, 5, 15, 272000);
    add_long("gpt-6-luna", 0.10, 0.01, 0.125, 0.50, 0.20, 0.02, 0.25, 0.75, 272000);
    add_long("gpt-5.6-sol", 4, 0.40, 5, 20, 8, 0.80, 10, 30, 272000);
    add_long("gpt-5.6-terra", 2, 0.20, 2.50, 12, 4, 0.40, 5, 18, 272000);
    add_long("gpt-5.6-luna", 0.20, 0.02, 0.25, 1.20, 0.40, 0.04, 0.50, 1.80, 272000);
    add("claude-fable-5-2", 8, 0.20, 10, 40);
    add("claude-fable-5-1", 10, 0.25, 12.50, 50);
    add("claude-fable-5", 10, 1, 12.50, 50);
    add("claude-opus-5-5", 4, 0.20, 5, 20);
    add("claude-opus-5", 5, 0.50, 6.25, 25);
    add("claude-opus-4-8", 5, 0.50, 6.25, 25);
    add("claude-opus-4-7", 5, 0.50, 6.25, 25);
    add("claude-opus-4-6", 5, 0.50, 6.25, 25);
    add("claude-sonnet-4-6", 3, 0.30, 3.75, 15);
    add("claude-sonnet-5-5", 2, 0.20, 2.50, 10);
    add("claude-sonnet-5", 2, 0.20, 2.50, 10);
    add_long("claude-haiku-5-5", 0.10, 0.01, 0.125, 0.50, 0.50, 0.05, 0.625, 2.50, 100000);
    add("claude-haiku-4-5", 1, 0.10, 1.25, 5);
    add("claude-sonnet-4-5", 3, 0.30, 3.75, 15);
    add("claude-opus-4-5", 5, 0.50, 6.25, 25);
    add("gemini-4-neon", 3.00, 0.15, 3.00, 15.00);
    add("gemini-4-hydrogen", 1.50, 0.075, 1.50, 7.50);
    add("gemini-4-carbon", 2.00, 0.10, 2.00, 10.00);
    add("gemini-4-argon", 2.00, 0.10, 2.00, 10.00);
    add_long("gemini-2.5-pro", 1.25, 0.125, 1.25, 10, 2.50, 0.25, 2.50, 15, 200000);
    add("gemini-2.5-flash", 0.30, 0.03, 0.30, 2.50);
    add("gemini-2.5-flash-lite", 0.10, 0.01, 0.10, 0.40);
    add("deepseek-v4-pro", 0.66, 0.022, 0.66, 1.98);
    add("deepseek-v4.1-flash", 0.15, 0.003, 0.15, 0.60);
    add("deepseek-v4-flash", 0.15, 0.003, 0.15, 0.60);
    add("deepseek-chat", 0.28, 0.028, 0.28, 0.42);
    add("deepseek-reasoner", 0.28, 0.028, 0.28, 0.42);
    add("kimi-k3.1-pro", 2.00, 0.20, 2.00, 10.00);
    add("kimi-k3", 2.00, 0.20, 3.00, 10.00);
    add("kimi-k2.7-code", 0.60, 0.10, 0.60, 3.50);
    add("kimi-k2.6", 0.60, 0.10, 0.60, 3.00);
    add("qwen3.8-max", 2.00, 0.25, 2.50, 6.00);
    add("qwen3.8-flash", 0.15, 0.016, 0.20, 0.47);
    add("glm-5.3", 1.40, 0.26, 1.40, 4.40);
    add("glm-5", 1.00, 0.20, 1.00, 3.20);
    add("glm-4.7", 0.60, 0.11, 0.60, 2.20);
    add_long("minimax-m3", 0.30, 0.06, 0.30, 1.20, 0.60, 0.12, 0.60, 2.40, 512000);
    add("minimax-m3.1-flash", 0.15, 0.015, 0.15, 0.60);
    add("mistral-large-4", 0.70, 0.07, 0.70, 2.10);
    add("gpt-oss-120b", 0.15, 0.075, 0.15, 0.60);
    add_long("grok-4.7", 2.00, 0.50, 2.00, 6.00, 4.00, 1.00, 4.00, 12.00, 200000);
    add("grok-4", 3.00, 0.75, 3.00, 15.00);
    return t;
  }();
  return table;
}

}  // namespace

std::string BaseModelName(const std::string& model) {
  std::string name = model;
  std::size_t at = name.find('@');
  if (at != std::string::npos) name.resize(at);
  std::size_t slash = name.rfind('/');
  if (slash != std::string::npos) name = name.substr(slash + 1);
  std::size_t colon = name.find(':');
  if (colon != std::string::npos) name.resize(colon);
  std::string low = ToLowerAscii(name);
  if (Table().count(low)) return low;
  for (const auto& entry : Table()) {
    if (low.size() > entry.first.size() + 1 && EndsWith(low, "-" + entry.first)) return entry.first;
  }
  for (const char* family : {"claude-", "gemini-", "deepseek-", "kimi-", "qwen", "glm-", "minimax-", "grok-",
                             "gpt-", "o1", "o3", "o4"}) {
    std::size_t pos = low.find(family);
    if (pos != std::string::npos) return low.substr(pos);
  }
  return low;
}

CostResult ComputeCost(const std::string& model, const Usage& usage) {
  CostResult result;
  std::string name = BaseModelName(model);
  auto it = Table().find(name);
  if (it == Table().end()) {
    // A gateway may append its own deployment prefix. Try the longest built-in suffix.
    for (const auto& entry : Table()) {
      if (name.size() > entry.first.size() && EndsWith(name, entry.first)) {
        it = Table().find(entry.first);
        break;
      }
    }
  }
  if (it == Table().end()) {
    if (usage.has_reported_cost) {
      result.usd = usage.reported_cost;
      result.known = true;
    }
    return result;
  }
  const Rate& rate = it->second;
  bool use_long = rate.has_long && usage.input_tokens > rate.long_above;
  double input = use_long ? rate.long_input : rate.input;
  double cached = use_long ? rate.long_cached : rate.cached;
  double write = use_long ? rate.long_write : rate.write;
  double output = use_long ? rate.long_output : rate.output;
  int64_t plain = std::max<int64_t>(usage.input_tokens - usage.cached_tokens - usage.cache_write_tokens, 0);
  result.usd = static_cast<double>(plain) * input + static_cast<double>(usage.cached_tokens) * cached +
               static_cast<double>(usage.cache_write_tokens) * write + static_cast<double>(usage.output_tokens) * output;
  result.known = true;
  return result;
}

}  // namespace feather