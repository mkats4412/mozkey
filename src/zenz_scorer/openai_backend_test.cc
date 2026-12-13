#include "zenz_scorer/openai_backend.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "testing/gunit.h"
#include "zenz/zenz_wire_protocol.h"

namespace mozc {
namespace zenz_scorer {
namespace {

std::shared_ptr<FallbackApiKeyProvider> MakeTestKeyProvider(
    std::optional<std::string> key) {
  return std::make_shared<FallbackApiKeyProvider>(
      KeychainConfig{"mozkey-zenz-fallback", ""}, "",
      [key](std::string_view, std::string_view) { return key; });
}

TEST(OpenAiBackendTest, SkipsDisabledPrimaryAndCallsFallbackDirectly) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  config.primary.enabled = false;

  std::vector<std::string> called_endpoints;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-test-key"),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        called_endpoints.push_back(req.endpoint);
        EXPECT_EQ(req.model, "gpt-5-luna");
        EXPECT_EQ(req.api_key, "sk-test-key");
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "良い天気";
        resp.debug = "ok";
        return resp;
      });

  PosixZenzRequest req;
  req.prompt = "イイテンキ";
  req.max_output_chars = 64;
  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
  EXPECT_EQ(resp.value, "良い天気");
  ASSERT_EQ(called_endpoints.size(), 1U);
  EXPECT_EQ(called_endpoints[0], "https://api.openai.com/v1/chat/completions");
}

TEST(OpenAiBackendTest, UsesPrimaryWhenEnabledAndFallsBackOnFailure) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  config.primary.enabled = true;

  std::vector<std::string> called_endpoints;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-test-key"),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        called_endpoints.push_back(req.endpoint);
        OpenAiHttpResponse resp;
        if (req.endpoint == config.primary.endpoint) {
          resp.status = OpenAiHttpStatus::kTimeout;
          resp.debug = "http_request_timeout";
          return resp;
        }
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "資料";
        resp.debug = "ok";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  PosixZenzRequest req;
  req.prompt = "シリョウ";
  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
  EXPECT_EQ(resp.value, "資料");
  ASSERT_EQ(called_endpoints.size(), 2U);
  EXPECT_EQ(called_endpoints[0], "https://api.sarashina.ai/v1/chat/completions");
  EXPECT_EQ(called_endpoints[1], "https://api.openai.com/v1/chat/completions");
}

TEST(OpenAiBackendTest, ReturnsPrimaryWhenEnabledAndSuccessful) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  config.primary.enabled = true;

  int call_count = 0;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-test-key"),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        ++call_count;
        EXPECT_EQ(req.endpoint, config.primary.endpoint);
        EXPECT_EQ(req.api_key, "sk-sarashina-key");
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "更級";
        resp.debug = "ok";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  PosixZenzRequest req;
  req.prompt = "サラシナ";
  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
  EXPECT_EQ(resp.value, "更級");
  EXPECT_EQ(call_count, 1);
}

TEST(OpenAiBackendTest, BlocksHalfwidthAndNumericInputFromAllRemoteBackends) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  config.primary.enabled = true;
  config.fallback.enabled = true;

  int call_count = 0;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-test-key"),
      [&](const OpenAiHttpRequest&) -> OpenAiHttpResponse {
        ++call_count;
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "should-never-be-called";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  const std::vector<std::string> blocked_prompts = {
      "P@ssw0rd1234",
      "4111-1111-1111-1111",
      "1234567890123456",
      "ﾊﾝｶｸｶﾀｶﾅ",
      "\xEE\xB8\x80" "カード4111" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "secret_token" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "\xEE\xB8\x81",
  };

  for (const std::string& prompt : blocked_prompts) {
    PosixZenzRequest req;
    req.prompt = prompt;
    const PosixZenzResponse resp = backend(req);
    EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusError) << prompt;
    EXPECT_EQ(resp.debug, "blocked_halfwidth_input") << prompt;
  }
  EXPECT_EQ(call_count, 0);
}

TEST(OpenAiBackendTest, AllowsJapaneseReadingWithProtectedPlaceholder) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  config.primary.enabled = true;

  int call_count = 0;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-test-key"),
      [&](const OpenAiHttpRequest&) -> OpenAiHttpResponse {
        ++call_count;
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "__MOZC_ZENZ_PROTECTED_0__を使う";
        resp.debug = "ok";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  PosixZenzRequest req;
  req.prompt = "\xEE\xB8\x80" "__MOZC_ZENZ_PROTECTED_0__ヲツカウ" "\xEE\xB8\x81";
  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
  EXPECT_EQ(call_count, 1);
}

}  // namespace
}  // namespace zenz_scorer
}  // namespace mozc
