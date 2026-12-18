#include "zenz_scorer/zenz_backend_config.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace mozc {
namespace zenz_scorer {
namespace {

constexpr size_t kMaxConfigFileBytes = 64 * 1024;
constexpr uint32_t kMinTimeoutMsec = 50;
constexpr uint32_t kMaxTimeoutMsec = 30000;
constexpr int kMinMaxTokens = 4;
constexpr int kMaxMaxTokens = 256;
constexpr int kMaxEndpointMaxTokens = 4096;

void SkipWhitespace(std::string_view json, size_t* pos) {
  while (*pos < json.size() &&
         std::isspace(static_cast<unsigned char>(json[*pos]))) {
    ++(*pos);
  }
}

bool AppendUtf8Codepoint(uint32_t cp, std::string* out) {
  if (cp > 0x10FFFF || (0xD800 <= cp && cp <= 0xDFFF)) {
    return false;
  }
  if (cp <= 0x7F) {
    out->push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
  return true;
}

int HexDigit(char c) {
  if ('0' <= c && c <= '9') return c - '0';
  if ('a' <= c && c <= 'f') return c - 'a' + 10;
  if ('A' <= c && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool ParseJsonString(std::string_view json, size_t* pos, std::string* out) {
  out->clear();
  SkipWhitespace(json, pos);
  if (*pos >= json.size() || json[*pos] != '"') {
    return false;
  }
  ++(*pos);

  while (*pos < json.size()) {
    const char c = json[(*pos)++];
    if (c == '"') {
      return true;
    }
    if (c != '\\') {
      if (static_cast<unsigned char>(c) < 0x20) {
        return false;
      }
      out->push_back(c);
      continue;
    }
    if (*pos >= json.size()) {
      return false;
    }
    const char esc = json[(*pos)++];
    switch (esc) {
      case '"':
      case '\\':
      case '/':
        out->push_back(esc);
        break;
      case 'b':
        out->push_back('\b');
        break;
      case 'f':
        out->push_back('\f');
        break;
      case 'n':
        out->push_back('\n');
        break;
      case 'r':
        out->push_back('\r');
        break;
      case 't':
        out->push_back('\t');
        break;
      case 'u': {
        if (*pos + 4 > json.size()) return false;
        uint32_t cp = 0;
        for (int i = 0; i < 4; ++i) {
          const int d = HexDigit(json[(*pos)++]);
          if (d < 0) return false;
          cp = (cp << 4) | static_cast<uint32_t>(d);
        }
        if (0xD800 <= cp && cp <= 0xDBFF) {
          if (*pos + 6 > json.size() || json[*pos] != '\\' ||
              json[*pos + 1] != 'u') {
            return false;
          }
          *pos += 2;
          uint32_t low = 0;
          for (int i = 0; i < 4; ++i) {
            const int d = HexDigit(json[(*pos)++]);
            if (d < 0) return false;
            low = (low << 4) | static_cast<uint32_t>(d);
          }
          if (low < 0xDC00 || low > 0xDFFF) return false;
          cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        }
        if (!AppendUtf8Codepoint(cp, out)) return false;
        break;
      }
      default:
        return false;
    }
  }
  return false;
}

bool SkipJsonValue(std::string_view json, size_t* pos);

bool SkipJsonContainer(std::string_view json, size_t* pos, char open_ch,
                       char close_ch) {
  if (*pos >= json.size() || json[*pos] != open_ch) return false;
  ++(*pos);
  SkipWhitespace(json, pos);
  if (*pos < json.size() && json[*pos] == close_ch) {
    ++(*pos);
    return true;
  }
  while (*pos < json.size()) {
    if (open_ch == '{') {
      std::string dummy_key;
      if (!ParseJsonString(json, pos, &dummy_key)) return false;
      SkipWhitespace(json, pos);
      if (*pos >= json.size() || json[*pos] != ':') return false;
      ++(*pos);
    }
    if (!SkipJsonValue(json, pos)) return false;
    SkipWhitespace(json, pos);
    if (*pos >= json.size()) return false;
    if (json[*pos] == close_ch) {
      ++(*pos);
      return true;
    }
    if (json[*pos] != ',') return false;
    ++(*pos);
  }
  return false;
}

bool SkipJsonValue(std::string_view json, size_t* pos) {
  SkipWhitespace(json, pos);
  if (*pos >= json.size()) return false;
  const char c = json[*pos];
  if (c == '"') {
    std::string dummy;
    return ParseJsonString(json, pos, &dummy);
  }
  if (c == '{') return SkipJsonContainer(json, pos, '{', '}');
  if (c == '[') return SkipJsonContainer(json, pos, '[', ']');
  if (json.substr(*pos, 4) == "true") {
    *pos += 4;
    return true;
  }
  if (json.substr(*pos, 5) == "false") {
    *pos += 5;
    return true;
  }
  if (json.substr(*pos, 4) == "null") {
    *pos += 4;
    return true;
  }
  if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
    while (*pos < json.size()) {
      const char nc = json[*pos];
      if (std::isdigit(static_cast<unsigned char>(nc)) || nc == '-' ||
          nc == '+' || nc == '.' || nc == 'e' || nc == 'E') {
        ++(*pos);
      } else {
        break;
      }
    }
    return true;
  }
  return false;
}

bool ParseJsonBool(std::string_view json, size_t* pos, bool* out) {
  SkipWhitespace(json, pos);
  if (json.substr(*pos, 4) == "true") {
    *pos += 4;
    *out = true;
    return true;
  }
  if (json.substr(*pos, 5) == "false") {
    *pos += 5;
    *out = false;
    return true;
  }
  return false;
}

bool ParseJsonUInt(std::string_view json, size_t* pos, uint64_t* out) {
  SkipWhitespace(json, pos);
  if (*pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[*pos]))) {
    return false;
  }
  uint64_t val = 0;
  while (*pos < json.size() &&
         std::isdigit(static_cast<unsigned char>(json[*pos]))) {
    const uint64_t digit = static_cast<uint64_t>(json[(*pos)++] - '0');
    if (val > (UINT64_MAX - digit) / 10) {
      return false;
    }
    val = val * 10 + digit;
  }
  *out = val;
  return true;
}

bool ParseEndpointObject(std::string_view json, size_t* pos,
                         OpenAiEndpointConfig* config) {
  SkipWhitespace(json, pos);
  if (*pos >= json.size() || json[*pos] != '{') return false;
  ++(*pos);
  SkipWhitespace(json, pos);
  if (*pos < json.size() && json[*pos] == '}') {
    ++(*pos);
    return true;
  }
  while (*pos < json.size()) {
    std::string key;
    if (!ParseJsonString(json, pos, &key)) return false;
    SkipWhitespace(json, pos);
    if (*pos >= json.size() || json[*pos] != ':') return false;
    ++(*pos);

    if (key == "enabled") {
      if (!ParseJsonBool(json, pos, &config->enabled)) return false;
    } else if (key == "endpoint") {
      if (!ParseJsonString(json, pos, &config->endpoint)) return false;
    } else if (key == "model") {
      if (!ParseJsonString(json, pos, &config->model)) return false;
    } else if (key == "timeout_msec") {
      uint64_t v = 0;
      if (!ParseJsonUInt(json, pos, &v)) return false;
      config->timeout_msec = static_cast<uint32_t>(
          std::clamp<uint64_t>(v, kMinTimeoutMsec, kMaxTimeoutMsec));
    } else if (key == "api_key_env") {
      if (!ParseJsonString(json, pos, &config->api_key_env)) return false;
    } else if (key == "max_tokens") {
      uint64_t v = 0;
      if (!ParseJsonUInt(json, pos, &v)) return false;
      config->max_tokens = static_cast<int>(
          std::clamp<uint64_t>(v, kMinMaxTokens, kMaxEndpointMaxTokens));
    } else {
      if (!SkipJsonValue(json, pos)) return false;
    }

    SkipWhitespace(json, pos);
    if (*pos >= json.size()) return false;
    if (json[*pos] == '}') {
      ++(*pos);
      return true;
    }
    if (json[*pos] != ',') return false;
    ++(*pos);
  }
  return false;
}

bool ParseKeychainObject(std::string_view json, size_t* pos,
                         KeychainConfig* config) {
  SkipWhitespace(json, pos);
  if (*pos >= json.size() || json[*pos] != '{') return false;
  ++(*pos);
  SkipWhitespace(json, pos);
  if (*pos < json.size() && json[*pos] == '}') {
    ++(*pos);
    return true;
  }
  while (*pos < json.size()) {
    std::string key;
    if (!ParseJsonString(json, pos, &key)) return false;
    SkipWhitespace(json, pos);
    if (*pos >= json.size() || json[*pos] != ':') return false;
    ++(*pos);

    if (key == "service") {
      if (!ParseJsonString(json, pos, &config->service)) return false;
    } else if (key == "account") {
      if (!ParseJsonString(json, pos, &config->account)) return false;
    } else {
      if (!SkipJsonValue(json, pos)) return false;
    }

    SkipWhitespace(json, pos);
    if (*pos >= json.size()) return false;
    if (json[*pos] == '}') {
      ++(*pos);
      return true;
    }
    if (json[*pos] != ',') return false;
    ++(*pos);
  }
  return false;
}

bool ParseBoolEnv(const char* name, bool* out) {
  const char* val = std::getenv(name);
  if (val == nullptr || val[0] == '\0') {
    return false;
  }
  const std::string_view sv(val);
  if (sv == "1" || sv == "true" || sv == "TRUE" || sv == "yes") {
    *out = true;
    return true;
  }
  if (sv == "0" || sv == "false" || sv == "FALSE" || sv == "no") {
    *out = false;
    return true;
  }
  return false;
}

void ApplyEnvOverrides(ZenzBackendConfig* config) {
  bool b = false;
  if (ParseBoolEnv("MOZKEY_ZENZ_PRIMARY_ENABLED", &b)) {
    config->primary.enabled = b;
  }
  if (const char* url = std::getenv("MOZKEY_ZENZ_PRIMARY_URL");
      url != nullptr && url[0] != '\0') {
    config->primary.endpoint = url;
  }
  if (const char* model = std::getenv("MOZKEY_ZENZ_PRIMARY_MODEL");
      model != nullptr && model[0] != '\0') {
    config->primary.model = model;
  }
  if (const char* url = std::getenv("MOZKEY_ZENZ_FALLBACK_URL");
      url != nullptr && url[0] != '\0') {
    config->fallback.endpoint = url;
  }
  if (const char* model = std::getenv("MOZKEY_ZENZ_FALLBACK_MODEL");
      model != nullptr && model[0] != '\0') {
    config->fallback.model = model;
  }
  if (ParseBoolEnv("MOZKEY_ZENZ_MANUAL_ENABLED", &b)) {
    config->manual.enabled = b;
  }
  if (const char* url = std::getenv("MOZKEY_ZENZ_MANUAL_URL");
      url != nullptr && url[0] != '\0') {
    config->manual.endpoint = url;
  }
  if (const char* model = std::getenv("MOZKEY_ZENZ_MANUAL_MODEL");
      model != nullptr && model[0] != '\0') {
    config->manual.model = model;
  }
}

std::optional<std::string> LookupMacKeychainPassword(
    std::string_view service, std::string_view account) {
#if defined(__APPLE__)
  if (service.empty()) {
    return std::nullopt;
  }
  CFStringRef service_ref = CFStringCreateWithBytes(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(service.data()),
      static_cast<CFIndex>(service.size()), kCFStringEncodingUTF8, false);
  if (service_ref == nullptr) {
    return std::nullopt;
  }

  CFMutableDictionaryRef query = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  if (query == nullptr) {
    CFRelease(service_ref);
    return std::nullopt;
  }

  CFDictionaryAddValue(query, kSecClass, kSecClassGenericPassword);
  CFDictionaryAddValue(query, kSecAttrService, service_ref);
  CFDictionaryAddValue(query, kSecReturnData, kCFBooleanTrue);
  CFDictionaryAddValue(query, kSecMatchLimit, kSecMatchLimitOne);

  CFStringRef account_ref = nullptr;
  if (!account.empty()) {
    account_ref = CFStringCreateWithBytes(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(account.data()),
        static_cast<CFIndex>(account.size()), kCFStringEncodingUTF8, false);
    if (account_ref != nullptr) {
      CFDictionaryAddValue(query, kSecAttrAccount, account_ref);
    }
  }

  CFTypeRef result = nullptr;
  const OSStatus status = SecItemCopyMatching(query, &result);

  if (account_ref != nullptr) {
    CFRelease(account_ref);
  }
  CFRelease(query);
  CFRelease(service_ref);

  if (status != errSecSuccess || result == nullptr) {
    if (result != nullptr) {
      CFRelease(result);
    }
    return std::nullopt;
  }

  std::optional<std::string> password;
  if (CFGetTypeID(result) == CFDataGetTypeID()) {
    CFDataRef data = static_cast<CFDataRef>(result);
    const CFIndex length = CFDataGetLength(data);
    if (length > 0) {
      const UInt8* bytes = CFDataGetBytePtr(data);
      std::string value(reinterpret_cast<const char*>(bytes),
                        static_cast<size_t>(length));
      while (!value.empty() &&
             (value.back() == '\n' || value.back() == '\r')) {
        value.pop_back();
      }
      if (!value.empty()) {
        password = std::move(value);
      }
    }
  }
  CFRelease(result);
  return password;
#else
  static_cast<void>(service);
  static_cast<void>(account);
  return std::nullopt;
#endif
}

}  // namespace

ZenzBackendConfig DefaultZenzBackendConfig() {
  ZenzBackendConfig config;
  config.mode = ScorerBackendMode::kLlamaServer;

  // Normal live conversion uses the local llama-server (zenz) by default;
  // remote primary/fallback endpoints are disabled unless explicitly enabled.
  config.primary.enabled = false;
  config.primary.endpoint = "https://api.sarashina.ai/v1/chat/completions";
  config.primary.model = "sarashina3-nano";
  config.primary.timeout_msec = 1500;
  config.primary.api_key_env = "MOZKEY_SARASHINA_API_KEY";

  config.fallback.enabled = false;
  config.fallback.endpoint = "https://api.openai.com/v1/chat/completions";
  config.fallback.model = "gpt-5-luna";
  config.fallback.timeout_msec = 1800;
  config.fallback.api_key_env = "MOZKEY_FALLBACK_API_KEY";

  // Manual forced full-composition correction backend (Ctrl+F10).
  config.manual.enabled = true;
  config.manual.endpoint = "https://api.sarashina.ai/v1/chat/completions";
  config.manual.model = "sarashina3.2-mini-thinking";
  config.manual.timeout_msec = 12000;
  config.manual.api_key_env = "MOZKEY_SARASHINA_API_KEY";
  config.manual.max_tokens = 2048;

  config.keychain.service = "mozkey-zenz-fallback";
  config.keychain.account = "";
  config.max_tokens = 64;
  return config;
}

std::string DefaultZenzBackendConfigPath() {
  if (const char* override_path = std::getenv("MOZKEY_ZENZ_BACKEND_CONFIG");
      override_path != nullptr && override_path[0] != '\0') {
    return std::string(override_path);
  }
#if defined(_WIN32)
  if (const char* appdata = std::getenv("APPDATA");
      appdata != nullptr && appdata[0] != '\0') {
    std::string path(appdata);
    if (path.back() != '\\' && path.back() != '/') {
      path.push_back('\\');
    }
    return path + "Mozc\\zenz_backend.json";
  }
  return "";
#else
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME");
      xdg != nullptr && xdg[0] != '\0') {
    std::string path(xdg);
    if (path.back() != '/') {
      path.push_back('/');
    }
    return path + "mozkey/zenz_backend.json";
  }
  if (const char* home = std::getenv("HOME");
      home != nullptr && home[0] != '\0') {
    std::string path(home);
    if (path.back() != '/') {
      path.push_back('/');
    }
    return path + ".config/mozkey/zenz_backend.json";
  }
  return "";
#endif
}

bool ParseZenzBackendConfigJson(std::string_view json,
                                ZenzBackendConfig* out_config) {
  if (out_config == nullptr) return false;
  ZenzBackendConfig config = DefaultZenzBackendConfig();

  size_t pos = 0;
  SkipWhitespace(json, &pos);
  if (pos >= json.size() || json[pos] != '{') return false;
  ++pos;
  SkipWhitespace(json, &pos);
  if (pos < json.size() && json[pos] == '}') {
    *out_config = std::move(config);
    return true;
  }

  while (pos < json.size()) {
    std::string key;
    if (!ParseJsonString(json, &pos, &key)) return false;
    SkipWhitespace(json, &pos);
    if (pos >= json.size() || json[pos] != ':') return false;
    ++pos;

    if (key == "mode") {
      std::string mode_str;
      if (!ParseJsonString(json, &pos, &mode_str)) return false;
      if (mode_str == "llama_server") {
        config.mode = ScorerBackendMode::kLlamaServer;
      } else {
        config.mode = ScorerBackendMode::kOpenAi;
      }
    } else if (key == "max_tokens") {
      uint64_t v = 0;
      if (!ParseJsonUInt(json, &pos, &v)) return false;
      config.max_tokens = static_cast<int>(
          std::clamp<uint64_t>(v, kMinMaxTokens, kMaxMaxTokens));
    } else if (key == "primary") {
      if (!ParseEndpointObject(json, &pos, &config.primary)) return false;
    } else if (key == "fallback") {
      if (!ParseEndpointObject(json, &pos, &config.fallback)) return false;
    } else if (key == "manual") {
      if (!ParseEndpointObject(json, &pos, &config.manual)) return false;
    } else if (key == "keychain") {
      if (!ParseKeychainObject(json, &pos, &config.keychain)) return false;
    } else {
      if (!SkipJsonValue(json, &pos)) return false;
    }

    SkipWhitespace(json, &pos);
    if (pos >= json.size()) return false;
    if (json[pos] == '}') {
      *out_config = std::move(config);
      return true;
    }
    if (json[pos] != ',') return false;
    ++pos;
  }
  return false;
}

ZenzBackendConfig LoadZenzBackendConfig(std::string_view config_path) {
  ZenzBackendConfig config = DefaultZenzBackendConfig();
  const std::string resolved_path = config_path.empty()
                                        ? DefaultZenzBackendConfigPath()
                                        : std::string(config_path);
  if (!resolved_path.empty()) {
    std::ifstream ifs(resolved_path, std::ios::binary);
    if (ifs.is_open()) {
      std::ostringstream oss;
      char buffer[4096];
      size_t total = 0;
      while (ifs.good() && total < kMaxConfigFileBytes) {
        ifs.read(buffer, sizeof(buffer));
        const std::streamsize read_bytes = ifs.gcount();
        if (read_bytes <= 0) break;
        const size_t take = std::min<size_t>(
            static_cast<size_t>(read_bytes), kMaxConfigFileBytes - total);
        oss.write(buffer, static_cast<std::streamsize>(take));
        total += take;
      }
      ZenzBackendConfig parsed;
      if (ParseZenzBackendConfigJson(oss.str(), &parsed)) {
        config = std::move(parsed);
      }
    }
  }
  ApplyEnvOverrides(&config);
  return config;
}

std::optional<std::string> LookupVoiceImeApiKey(
    std::string_view provider_key, std::string_view keys_file_path) {
  if (provider_key.empty()) {
    return std::nullopt;
  }

  std::string path(keys_file_path);
  if (path.empty()) {
#if !defined(_WIN32)
    if (const char* home = std::getenv("HOME");
        home != nullptr && home[0] != '\0') {
      path = home;
      if (path.back() != '/') {
        path.push_back('/');
      }
      path += ".voiceime/api_keys.json";
    }
#endif
  }
  if (path.empty()) {
    return std::nullopt;
  }

  std::ifstream ifs(path, std::ios::in | std::ios::binary);
  if (!ifs.is_open()) {
    return std::nullopt;
  }
  std::ostringstream oss;
  char buf[4096];
  size_t total = 0;
  constexpr size_t kMaxKeysFileBytes = 64 * 1024;
  while (ifs.read(buf, sizeof(buf)) || ifs.gcount() > 0) {
    const size_t n = static_cast<size_t>(ifs.gcount());
    total += n;
    if (total > kMaxKeysFileBytes) {
      return std::nullopt;
    }
    oss.write(buf, static_cast<std::streamsize>(n));
  }

  const std::string json = oss.str();
  size_t pos = 0;
  SkipWhitespace(json, &pos);
  if (pos >= json.size() || json[pos] != '{') {
    return std::nullopt;
  }
  ++pos;
  SkipWhitespace(json, &pos);
  if (pos < json.size() && json[pos] == '}') {
    return std::nullopt;
  }

  while (pos < json.size()) {
    std::string key;
    if (!ParseJsonString(json, &pos, &key)) {
      return std::nullopt;
    }
    SkipWhitespace(json, &pos);
    if (pos >= json.size() || json[pos] != ':') {
      return std::nullopt;
    }
    ++pos;
    SkipWhitespace(json, &pos);

    if (key == provider_key) {
      std::string value;
      if (!ParseJsonString(json, &pos, &value)) {
        return std::nullopt;
      }
      while (!value.empty() &&
             (value.back() == '\n' || value.back() == '\r')) {
        value.pop_back();
      }
      if (value.empty()) {
        return std::nullopt;
      }
      return value;
    }

    if (!SkipJsonValue(json, &pos)) {
      return std::nullopt;
    }
    SkipWhitespace(json, &pos);
    if (pos >= json.size() || json[pos] == '}') {
      return std::nullopt;
    }
    if (json[pos] != ',') {
      return std::nullopt;
    }
    ++pos;
  }
  return std::nullopt;
}

FallbackApiKeyProvider::FallbackApiKeyProvider(
    KeychainConfig keychain_config, std::string env_var_name,
    std::string voiceime_provider_key)
    : FallbackApiKeyProvider(std::move(keychain_config),
                             std::move(env_var_name),
                             LookupMacKeychainPassword,
                             std::move(voiceime_provider_key)) {}

FallbackApiKeyProvider::FallbackApiKeyProvider(
    KeychainConfig keychain_config, std::string env_var_name,
    KeychainLookupFn keychain_lookup, std::string voiceime_provider_key,
    std::string voiceime_keys_path)
    : keychain_config_(std::move(keychain_config)),
      env_var_name_(std::move(env_var_name)),
      keychain_lookup_(std::move(keychain_lookup)),
      voiceime_provider_key_(std::move(voiceime_provider_key)),
      voiceime_keys_path_(std::move(voiceime_keys_path)) {}

std::optional<std::string> FallbackApiKeyProvider::FetchUncached() const {
#if defined(__APPLE__)
  if (keychain_lookup_) {
    if (auto key = keychain_lookup_(keychain_config_.service,
                                    keychain_config_.account);
        key.has_value() && !key->empty()) {
      return key;
    }
  }
#else
  static_cast<void>(keychain_config_);
#endif
  if (!env_var_name_.empty()) {
    if (const char* env_val = std::getenv(env_var_name_.c_str());
        env_val != nullptr && env_val[0] != '\0') {
      return std::string(env_val);
    }
  }
  if (!voiceime_provider_key_.empty()) {
    if (auto key = LookupVoiceImeApiKey(voiceime_provider_key_,
                                        voiceime_keys_path_);
        key.has_value() && !key->empty()) {
      return key;
    }
  }
  return std::nullopt;
}

std::optional<std::string> FallbackApiKeyProvider::GetApiKey(
    bool retry_if_empty) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (initialized_ && (cached_key_.has_value() || !retry_if_empty)) {
    return cached_key_;
  }
  cached_key_ = FetchUncached();
  initialized_ = true;
  return cached_key_;
}

void FallbackApiKeyProvider::ClearCache() {
  std::lock_guard<std::mutex> lock(mutex_);
  initialized_ = false;
  cached_key_.reset();
}

}  // namespace zenz_scorer
}  // namespace mozc
