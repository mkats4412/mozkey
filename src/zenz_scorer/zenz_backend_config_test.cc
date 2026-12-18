#include "zenz_scorer/zenz_backend_config.h"

#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

#include "testing/gunit.h"

namespace mozc {
namespace zenz_scorer {
namespace {

TEST(ZenzBackendConfigTest, DefaultsUseLocalLlamaAndEnableManualSarashina) {
  const ZenzBackendConfig config = DefaultZenzBackendConfig();
  EXPECT_EQ(config.mode, ScorerBackendMode::kLlamaServer);
  EXPECT_FALSE(config.primary.enabled);
  EXPECT_EQ(config.primary.endpoint,
            "https://api.sarashina.ai/v1/chat/completions");
  EXPECT_EQ(config.primary.model, "sarashina3-nano");
  EXPECT_EQ(config.primary.timeout_msec, 1500U);
  EXPECT_EQ(config.primary.api_key_env, "MOZKEY_SARASHINA_API_KEY");

  EXPECT_FALSE(config.fallback.enabled);
  EXPECT_EQ(config.fallback.endpoint,
            "https://api.openai.com/v1/chat/completions");
  EXPECT_EQ(config.fallback.model, "gpt-5-luna");
  EXPECT_EQ(config.fallback.timeout_msec, 1800U);
  EXPECT_EQ(config.fallback.api_key_env, "MOZKEY_FALLBACK_API_KEY");

  EXPECT_TRUE(config.manual.enabled);
  EXPECT_EQ(config.manual.endpoint,
            "https://api.sarashina.ai/v1/chat/completions");
  EXPECT_EQ(config.manual.model, "sarashina3.2-mini-thinking");
  EXPECT_EQ(config.manual.timeout_msec, 12000U);
  EXPECT_EQ(config.manual.api_key_env, "MOZKEY_SARASHINA_API_KEY");
  EXPECT_EQ(config.manual.max_tokens, 2048);

  EXPECT_EQ(config.keychain.service, "mozkey-zenz-fallback");
}

TEST(ZenzBackendConfigTest, ParsesPrimaryEnableAndCustomModels) {
  constexpr std::string_view kJson = R"({
    "mode": "openai",
    "max_tokens": 96,
    "primary": {
      "enabled": true,
      "endpoint": "http://127.0.0.1:18080/v1/chat/completions",
      "model": "sarashina2.2-1b",
      "timeout_msec": 350
    },
    "fallback": {
      "enabled": true,
      "endpoint": "https://api.openai.com/v1/chat/completions",
      "model": "gpt-5-luna",
      "timeout_msec": 2000
    },
    "manual": {
      "enabled": true,
      "endpoint": "https://api.sarashina.ai/v1/chat/completions",
      "model": "sarashina3.2-mini-thinking",
      "timeout_msec": 15000,
      "max_tokens": 2048
    },
    "keychain": {
      "service": "custom-service",
      "account": "custom-account"
    }
  })";

  ZenzBackendConfig config;
  ASSERT_TRUE(ParseZenzBackendConfigJson(kJson, &config));
  EXPECT_EQ(config.mode, ScorerBackendMode::kOpenAi);
  EXPECT_EQ(config.max_tokens, 96);
  EXPECT_TRUE(config.primary.enabled);
  EXPECT_EQ(config.primary.endpoint,
            "http://127.0.0.1:18080/v1/chat/completions");
  EXPECT_EQ(config.primary.model, "sarashina2.2-1b");
  EXPECT_EQ(config.primary.timeout_msec, 350U);
  EXPECT_EQ(config.fallback.model, "gpt-5-luna");
  EXPECT_EQ(config.fallback.timeout_msec, 2000U);
  EXPECT_TRUE(config.manual.enabled);
  EXPECT_EQ(config.manual.model, "sarashina3.2-mini-thinking");
  EXPECT_EQ(config.manual.timeout_msec, 15000U);
  EXPECT_EQ(config.manual.max_tokens, 2048);
  EXPECT_EQ(config.keychain.service, "custom-service");
  EXPECT_EQ(config.keychain.account, "custom-account");
}

TEST(ZenzBackendConfigTest, CachesKeyLookupInMemory) {
  int calls = 0;
  FallbackApiKeyProvider provider(
      KeychainConfig{"mozkey-zenz-fallback", ""}, "",
      [&calls](std::string_view service,
               std::string_view account) -> std::optional<std::string> {
        ++calls;
        EXPECT_EQ(service, "mozkey-zenz-fallback");
        EXPECT_TRUE(account.empty());
        return "sk-test-synthetic-key";
      });

  EXPECT_EQ(provider.GetApiKey(), std::optional<std::string>("sk-test-synthetic-key"));
  EXPECT_EQ(provider.GetApiKey(), std::optional<std::string>("sk-test-synthetic-key"));
#if defined(__APPLE__)
  EXPECT_EQ(calls, 1);
#else
  EXPECT_EQ(calls, 0);
#endif
}

TEST(ZenzBackendConfigTest, FallsBackToVoiceImeSharedKeysFile) {
  const std::string path =
      testing::TempDir() + "/synthetic_voiceime_api_keys.json";
  {
    std::ofstream ofs(path, std::ios::out | std::ios::trunc);
    ASSERT_TRUE(ofs.is_open());
    ofs << R"({"sarashina":"sk-synth-sara","openai":"sk-synth-openai"})";
  }

  EXPECT_EQ(LookupVoiceImeApiKey("sarashina", path),
            std::optional<std::string>("sk-synth-sara"));
  EXPECT_EQ(LookupVoiceImeApiKey("openai", path),
            std::optional<std::string>("sk-synth-openai"));
  EXPECT_EQ(LookupVoiceImeApiKey("missing", path), std::nullopt);

  FallbackApiKeyProvider provider(
      KeychainConfig{"mozkey-zenz-primary", ""}, "",
      [](std::string_view, std::string_view) -> std::optional<std::string> {
        return std::nullopt;
      },
      "sarashina", path);
  EXPECT_EQ(provider.GetApiKey(),
            std::optional<std::string>("sk-synth-sara"));

  std::remove(path.c_str());
}

}  // namespace
}  // namespace zenz_scorer
}  // namespace mozc
