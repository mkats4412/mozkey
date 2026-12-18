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
  config.fallback.enabled = true;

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
  config.fallback.enabled = true;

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

TEST(OpenAiBackendTest, UsesManualThinkingModelWhenManualFlagIsSet) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  std::vector<std::string> called_models;
  std::vector<int> called_max_tokens;
  std::vector<bool> called_manual_flags;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-fallback-key"),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        called_models.push_back(req.model);
        called_max_tokens.push_back(req.max_tokens);
        called_manual_flags.push_back(req.manual);
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "今日は良い天気です";
        resp.debug = "ok";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  PosixZenzRequest req;
  req.prompt = "\xEE\xB8\x80" "キョウハヨイテンキデス" "\xEE\xB8\x81";
  req.manual = true;
  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
  EXPECT_EQ(resp.value, "今日は良い天気です");
  EXPECT_EQ(resp.debug, "manual:ok");
  ASSERT_EQ(called_models.size(), 1U);
  EXPECT_EQ(called_models[0], "sarashina3.2-mini-thinking");
  EXPECT_EQ(called_max_tokens[0], 2048);
  ASSERT_EQ(called_manual_flags.size(), 1U);
  EXPECT_TRUE(called_manual_flags[0]);
}

TEST(OpenAiBackendTest, ManualFailureDoesNotFallBackToPrimaryOrFallback) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  config.primary.enabled = true;
  config.fallback.enabled = true;
  std::vector<std::string> called_models;
  std::vector<bool> called_manual_flags;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-fallback-key"),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        called_models.push_back(req.model);
        called_manual_flags.push_back(req.manual);
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kTimeout;
        resp.debug = "timeout";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  PosixZenzRequest req;
  req.prompt = "\xEE\xB8\x80" "ツウジョウヘンカン" "\xEE\xB8\x81";
  req.manual = true;
  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusTimeout);
  EXPECT_TRUE(resp.value.empty());
  EXPECT_EQ(resp.debug, "manual:timeout");
  ASSERT_EQ(called_models.size(), 1U);
  EXPECT_EQ(called_models[0], "sarashina3.2-mini-thinking");
  ASSERT_EQ(called_manual_flags.size(), 1U);
  EXPECT_TRUE(called_manual_flags[0]);
}

TEST(OpenAiBackendTest,
     ManualModeAllowsStrayLowercaseRomajiTypoButStillBlocksSecrets) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  int call_count = 0;
  auto backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider("sk-fallback-key"),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        ++call_count;
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "ファインチューニング";
        resp.debug = "ok";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  // Auto mode still blocks halfwidth romaji typos.
  {
    PosixZenzRequest req;
    req.prompt = "\xEE\xB8\x80" "ファイrンチューニング" "\xEE\xB8\x81";
    req.manual = false;
    const PosixZenzResponse resp = backend(req);
    EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusError);
    EXPECT_EQ(resp.debug, "blocked_halfwidth_input");
    EXPECT_EQ(call_count, 0);
  }

  // Manual mode (Ctrl+F10) allows a short stray lowercase romaji typo.
  {
    PosixZenzRequest req;
    req.prompt = "\xEE\xB8\x80" "ファイrンチューニング" "\xEE\xB8\x81";
    req.manual = true;
    const PosixZenzResponse resp = backend(req);
    EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
    EXPECT_EQ(resp.value, "ファインチューニング");
    EXPECT_EQ(call_count, 1);
  }

  // Manual mode still blocks digits, uppercase, symbols, halfwidth katakana,
  // and 3+ letter ASCII runs.
  const std::vector<std::string> blocked_manual_prompts = {
      "\xEE\xB8\x80" "P@ssw0rd1234" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "カード4111" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "パスワードabcd" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "ファイRンチューニング" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "ファイ_ンチューニング" "\xEE\xB8\x81",
      "\xEE\xB8\x80" "ﾊﾝｶｸｶﾀｶﾅ" "\xEE\xB8\x81",
  };
  for (const std::string& prompt : blocked_manual_prompts) {
    PosixZenzRequest req;
    req.prompt = prompt;
    req.manual = true;
    const PosixZenzResponse resp = backend(req);
    EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusError) << prompt;
    EXPECT_EQ(resp.debug, "blocked_halfwidth_input") << prompt;
  }
  EXPECT_EQ(call_count, 1);
}

TEST(OpenAiBackendTest, TranslateToEnglishRoutesToManualEndpoint) {
  ZenzBackendConfig config;
  config.manual.enabled = true;
  config.manual.endpoint = "https://api.sarashina.ai/v1/chat/completions";
  config.manual.model = "sarashina3.2-mini-thinking";
  config.manual.timeout_msec = 15000;
  config.manual.max_tokens = 2048;

  int call_count = 0;
  OpenAiHttpRequest captured_req;
  PosixZenzBackend backend = CreateOpenAiTwoStageBackend(
      config, MakeTestKeyProvider(std::nullopt),
      [&](const OpenAiHttpRequest& req) -> OpenAiHttpResponse {
        ++call_count;
        captured_req = req;
        OpenAiHttpResponse resp;
        resp.status = OpenAiHttpStatus::kOk;
        resp.value = "I am going mountain climbing tomorrow.";
        resp.debug = "http_200";
        return resp;
      },
      MakeTestKeyProvider("sk-sarashina-key"));

  PosixZenzRequest req;
  req.prompt = "\xEE\xB8\x80" "あすは登山に行きます" "\xEE\xB8\x81";
  req.manual = true;
  req.translate_to_english = true;
  req.max_output_chars = 256;

  const PosixZenzResponse resp = backend(req);
  EXPECT_EQ(call_count, 1);
  EXPECT_EQ(resp.status, ::mozc::zenz::kZenzWireStatusOk);
  EXPECT_EQ(resp.value, "I am going mountain climbing tomorrow.");
  EXPECT_EQ(resp.debug, "translate_en:http_200");
  EXPECT_TRUE(captured_req.manual);
  EXPECT_TRUE(captured_req.translate_to_english);
  EXPECT_EQ(captured_req.model, "sarashina3.2-mini-thinking");
}

}  // namespace
}  // namespace zenz_scorer
}  // namespace mozc
