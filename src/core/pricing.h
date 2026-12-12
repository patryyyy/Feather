#pragma once

#include <cstdint>
#include <string>

namespace feather {

struct Usage {
  int64_t input_tokens = 0;
  int64_t cached_tokens = 0;
  int64_t cache_write_tokens = 0;
  int64_t output_tokens = 0;
  int64_t reasoning_tokens = 0;
  bool has_reported_cost = false;
  double reported_cost = 0.0;
};

struct CostResult {
  double usd = 0.0;
  bool known = false;
};

CostResult ComputeCost(const std::string& model, const Usage& usage);
std::string BaseModelName(const std::string& model);

}  // namespace feather