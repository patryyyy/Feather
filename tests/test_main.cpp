#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "common/json.h"
#include "common/util.h"
#include "core/config.h"
#include "core/appsettings.h"
#include "core/http.h"
#include "core/paths.h"
#include "core/pricing.h"
#include "core/providers.h"
#include "core/session.h"
#include "core/shell.h"

using namespace feather;

static int failures = 0;

static void Check(bool condition, const char* name) {
  if (condition) {
    std::printf("ok   %s\n", name);
  } else {
    std::printf("FAIL %s\n", name);
    ++failures;
  }
}

int main() {
  Json value = Json::Parse(
      "{\"items\":[{\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_text\","
      "\"text\":\"hi\\u00e9\"}]}],\"n\":3}");
  Check(value["items"].is_array(), "json parses object");
  Check(value["items"][0]["content"][0]["text"].as_string() == std::string("hi\xc3\xa9"), "json unicode escape");
  Check(value["n"].as_int64() == 3, "json integer");
  std::string error;
  Json bad = Json::Parse("{\"x\":}", &error);
  Check(bad.is_null() && !error.empty(), "json rejects invalid input");
  std::string dumped = value.dump(1);
  Json round = Json::Parse(dumped, nullptr);
  Check(round["items"][0]["role"].as_string() == "user", "json round trip");

  Check(Base64Encode("hello") == "aGVsbG8=", "base64 encode");
  std::string decoded;
  Check(Base64Decode("aGVsbG8=", &decoded) && decoded == "hello", "base64 decode");
  Check(Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 abc");
  Check(Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "sha256 empty");

  SseParser parser;
  std::string got;
  auto handler = [&](const std::string& event, const std::string& data) {
    got += event + "|" + data + "\n";
    return true;
  };
  parser.Feed("event: delta\ndata: one\n\n: comment\ndata: two\ndata: three\n\n",
              static_cast<std::size_t>(std::strlen("event: delta\ndata: one\n\n: comment\ndata: two\ndata: three\n\n")),
              handler);
  parser.Flush(handler);
  Check(got == "delta|one\n|two\nthree\n", "sse event framing");

  Usage usage;
  usage.input_tokens = 100000;
  usage.output_tokens = 100000;
  CostResult cost = ComputeCost("gpt-6-astra", usage);
  Check(cost.known && cost.usd > 5.9 && cost.usd < 6.1, "pricing gpt-6-astra");

  Check(BaseModelName("gw-gpt-6-astra") == "gpt-6-astra", "base model name");
  Check(ErrorDetail("{\"error\":{\"message\":\"no credit\"}}") == "no credit", "error detail");

  Config cfg = Config::FromJson(Json::Parse("{\"model\":\"m\",\"bash_timeout_s\":5,\"workdir\":\"C:\\\\tmp\"}"));
  Check(cfg.model == "m" && cfg.bash_timeout_s == 5, "config load");

  Check(FirstLine("  hello world\nsecond", 80) == "hello world", "first line");

  std::wstring test_home = PathJoin(Utf8ToWide(GetEnvUtf8(L"TEMP")), L"feather-tests-" + Utf8ToWide(RandomHex(4)));
  EnsureDirectory(test_home);
  SetEnvUtf8(L"FEATHER_HOME", WideToUtf8(test_home));
  std::wstring work = PathJoin(test_home, L"work");
  EnsureDirectory(work);
  Config session_config;
  session_config.workdir = WideToUtf8(work);
  Session session;
  Check(session.Create(session_config, session_config.workdir), "session create");
  Check(PathExists(session.Path(L"transcript.json")), "session transcript file");
  Check(PathExists(session.Path(L"config.json")), "session config file");
  Session loaded;
  Check(loaded.Load(session.id), "session reload");
  Check(loaded.title == "New session", "session default title");
  Check(loaded.config.workdir == session_config.workdir, "session workdir");

  ShellRunner runner;
  ShellResult shell = runner.Run("echo paper-feather", work, 10, nullptr, PathJoin(test_home, L"output.txt"));
  Check(shell.launched && shell.exit_code == 0, "shell exits 0");
  Check(shell.output.find("paper-feather") != std::string::npos, "shell captures output");
  ShellResult slow = runner.Run("ping -n 20 127.0.0.1 >nul", work, 1, nullptr,
                                PathJoin(test_home, L"slow.txt"));
  Check(slow.launched && slow.killed, "shell timeout kills the command");

  AppSettings app;
  ProviderSpec provider;
  provider.id = "provider-test";
  provider.name = "Test provider";
  provider.protocol = "openai-chat";
  provider.base_url = "http://127.0.0.1:9999/v1";
  ModelSpec model;
  model.id = "model-test";
  model.name = "test-model";
  model.context_window = 1048576;
  model.reasoning_levels = {"off", "low", "high", "max"};
  provider.models.push_back(model);
  app.providers.push_back(provider);
  WorkspaceSpec workspace;
  workspace.id = "workspace-test";
  workspace.name = "Test workspace";
  workspace.path = WideToUtf8(work);
  app.workspaces.push_back(workspace);
  app.selected_workspace = workspace.id;
  Check(app.Save(PathJoin(test_home, L"settings.json")), "app settings save");
  AppSettings loaded_app = AppSettings::Load(PathJoin(test_home, L"settings.json"));
  Check(loaded_app.providers.size() == 1 && loaded_app.providers[0].models.size() == 1, "app settings reload");
  Check(loaded_app.providers[0].models[0].reasoning_levels.size() == 4, "model reasoning levels");
  Config built = BuildSessionConfig(loaded_app, loaded_app.providers[0], loaded_app.providers[0].models[0], "max",
                                    loaded_app.workspaces[0]);
  Check(built.provider_id == provider.id && built.model_id == model.id, "session config provider ids");
  Check(built.context_window == 1048576 && built.reasoning_effort == "max", "session config model fields");

  Check(SaveProviderKey(provider.id, "secret-value"), "provider key save");
  std::string stored_key;
  Check(LoadProviderKey(provider.id, &stored_key) && stored_key == "secret-value", "provider key dpapi");
  ClearProviderKey(provider.id);
  Check(!LoadProviderKey(provider.id, &stored_key), "provider key clear");

  if (failures) {
    std::printf("%d test(s) failed\n", failures);
    return 1;
  }
  std::printf("all tests passed\n");
  return 0;
}