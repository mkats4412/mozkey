#ifndef MOZC_ZENZ_SCORER_ZENZ_BACKEND_CONFIG_H_
#define MOZC_ZENZ_SCORER_ZENZ_BACKEND_CONFIG_H_

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace mozc {
namespace zenz_scorer {

enum class ScorerBackendMode {
  kOpenAi,
  kLlamaServer,
};

struct OpenAiEndpointConfig {
  bool enabled = false;
  std::string endpoint;
  std::string model;
  uint32_t timeout_msec = 400;
  std::string api_key_env;
  int max_tokens = 0;  // 0 means inherit ZenzBackendConfig::max_tokens.
};

struct KeychainConfig {
  std::string service = "mozkey-zenz-fallback";
  std::string account;
};

struct ZenzBackendConfig {
  ScorerBackendMode mode = ScorerBackendMode::kLlamaServer;
  OpenAiEndpointConfig primary;
  OpenAiEndpointConfig fallback;
  OpenAiEndpointConfig manual;
  KeychainConfig keychain;
  int max_tokens = 64;
};

// Returns default config with local llama-server enabled for normal live
// conversion (mode=kLlamaServer, primary/fallback disabled) and Sarashina
// thinking (sarashina3.2-mini-thinking) enabled for explicit manual forced
// correction (Ctrl+F10).
ZenzBackendConfig DefaultZenzBackendConfig();

// Resolves the local configuration file path:
//   1. MOZKEY_ZENZ_BACKEND_CONFIG environment variable if set and non-empty.
//   2. POSIX: $XDG_CONFIG_HOME/mozkey/zenz_backend.json or
//      $HOME/.config/mozkey/zenz_backend.json.
//   3. Windows: %APPDATA%\Mozc\zenz_backend.json.
std::string DefaultZenzBackendConfigPath();

// Loads configuration from |config_path| (or DefaultZenzBackendConfigPath() if
// empty), falling back to DefaultZenzBackendConfig() for any missing file or
// unspecified field.  Never reads plaintext API keys from the config file.
ZenzBackendConfig LoadZenzBackendConfig(std::string_view config_path = {});

// Parses a JSON config string on top of DefaultZenzBackendConfig().
bool ParseZenzBackendConfigJson(std::string_view json,
                                ZenzBackendConfig* out_config);

// Reads a single provider API key (e.g. "sarashina", "openai") from VoiceIME's
// shared local key store (~/.voiceime/api_keys.json, or |keys_file_path| if
// non-empty). Returns std::nullopt if the file or key is absent/invalid.
std::optional<std::string> LookupVoiceImeApiKey(
    std::string_view provider_key, std::string_view keys_file_path = {});

// Thread-safe, in-memory cached API key provider.
// On macOS, queries Security.framework Keychain (SecItemCopyMatching) first,
// then falls back to the configured environment variable, and finally to
// VoiceIME's shared ~/.voiceime/api_keys.json when |voiceime_provider_key| is
// set. On other platforms, reads the environment variable and then the shared
// key store.
class FallbackApiKeyProvider final {
 public:
  using KeychainLookupFn = std::function<std::optional<std::string>(
      std::string_view service, std::string_view account)>;

  explicit FallbackApiKeyProvider(KeychainConfig keychain_config,
                                  std::string env_var_name,
                                  std::string voiceime_provider_key = {});
  FallbackApiKeyProvider(KeychainConfig keychain_config,
                         std::string env_var_name,
                         KeychainLookupFn keychain_lookup,
                         std::string voiceime_provider_key = {},
                         std::string voiceime_keys_path = {});

  FallbackApiKeyProvider(const FallbackApiKeyProvider&) = delete;
  FallbackApiKeyProvider& operator=(const FallbackApiKeyProvider&) = delete;

  // Returns the cached API key, or std::nullopt if unavailable.
  // Lookups are cached after the first call that finds a non-empty key, or
  // after a negative lookup unless |retry_if_empty| is true.
  std::optional<std::string> GetApiKey(bool retry_if_empty = false);

  void ClearCache();

 private:
  std::optional<std::string> FetchUncached() const;

  KeychainConfig keychain_config_;
  std::string env_var_name_;
  KeychainLookupFn keychain_lookup_;
  std::string voiceime_provider_key_;
  std::string voiceime_keys_path_;
  std::mutex mutex_;
  bool initialized_ = false;
  std::optional<std::string> cached_key_;
};

}  // namespace zenz_scorer
}  // namespace mozc

#endif  // MOZC_ZENZ_SCORER_ZENZ_BACKEND_CONFIG_H_
