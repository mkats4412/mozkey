#include "zenz_scorer/openai_backend.h"

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "zenz/zenz_wire_protocol.h"
#include "zenz_scorer/openai_prompt_adapter.h"

namespace mozc {
namespace zenz_scorer {
namespace {

PosixZenzResponse ToPosixResponse(OpenAiHttpResponse http_resp,
                                  const char* stage_prefix) {
  PosixZenzResponse resp;
  resp.debug = std::string(stage_prefix) + ":" +
               (http_resp.debug.empty() ? "unknown" : http_resp.debug);
  switch (http_resp.status) {
    case OpenAiHttpStatus::kOk:
      resp.status = ::mozc::zenz::kZenzWireStatusOk;
      resp.value = std::move(http_resp.value);
      break;
    case OpenAiHttpStatus::kTimeout:
      resp.status = ::mozc::zenz::kZenzWireStatusTimeout;
      break;
    case OpenAiHttpStatus::kCancelled:
    case OpenAiHttpStatus::kError:
      resp.status = ::mozc::zenz::kZenzWireStatusError;
      break;
  }
  return resp;
}

std::string ReadOptionalEnv(const std::string& env_name) {
  if (env_name.empty()) {
    return "";
  }
  if (const char* val = std::getenv(env_name.c_str());
      val != nullptr && val[0] != '\0') {
    return std::string(val);
  }
  return "";
}

// Decode a single UTF-8 codepoint starting at *pos. Returns false on malformed
// UTF-8.
bool DecodeUtf8Codepoint(std::string_view text, size_t* pos, uint32_t* out) {
  if (*pos >= text.size()) return false;
  const unsigned char b0 = static_cast<unsigned char>(text[*pos]);
  if (b0 < 0x80u) {
    *out = b0;
    *pos += 1;
    return true;
  }
  if ((b0 & 0xE0u) == 0xC0u) {
    if (*pos + 2 > text.size()) return false;
    const unsigned char b1 = static_cast<unsigned char>(text[*pos + 1]);
    if ((b1 & 0xC0u) != 0x80u) return false;
    const uint32_t cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
    if (cp < 0x80u) return false;
    *out = cp;
    *pos += 2;
    return true;
  }
  if ((b0 & 0xF0u) == 0xE0u) {
    if (*pos + 3 > text.size()) return false;
    const unsigned char b1 = static_cast<unsigned char>(text[*pos + 1]);
    const unsigned char b2 = static_cast<unsigned char>(text[*pos + 2]);
    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
    const uint32_t cp =
        ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
    if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
    *out = cp;
    *pos += 3;
    return true;
  }
  if ((b0 & 0xF8u) == 0xF0u) {
    if (*pos + 4 > text.size()) return false;
    const unsigned char b1 = static_cast<unsigned char>(text[*pos + 1]);
    const unsigned char b2 = static_cast<unsigned char>(text[*pos + 2]);
    const unsigned char b3 = static_cast<unsigned char>(text[*pos + 3]);
    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u ||
        (b3 & 0xC0u) != 0x80u) {
      return false;
    }
    const uint32_t cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) |
                        ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
    if (cp < 0x10000u || cp > 0x10FFFFu) return false;
    *out = cp;
    *pos += 4;
    return true;
  }
  return false;
}

bool TrySkipProtectedPlaceholder(std::string_view text, size_t* pos) {
  constexpr std::string_view kPrefix = "__MOZC_ZENZ_PROTECTED_";
  constexpr std::string_view kSuffix = "__";
  if (text.substr(*pos, kPrefix.size()) != kPrefix) {
    return false;
  }
  size_t cursor = *pos + kPrefix.size();
  const size_t digits_start = cursor;
  while (cursor < text.size() &&
         std::isdigit(static_cast<unsigned char>(text[cursor]))) {
    ++cursor;
  }
  if (cursor == digits_start ||
      text.substr(cursor, kSuffix.size()) != kSuffix) {
    return false;
  }
  *pos = cursor + kSuffix.size();
  return true;
}

bool IsHalfwidthCodepoint(uint32_t cp) {
  return cp <= 0x7Fu || (cp >= 0xFF61u && cp <= 0xFF9Fu) ||
         (cp >= 0xFFA0u && cp <= 0xFFDCu) || (cp >= 0xFFE8u && cp <= 0xFFEEu);
}

bool IsJapaneseScriptCodepoint(uint32_t cp) {
  return (cp >= 0x3040u && cp <= 0x309Fu) ||  // Hiragana
         (cp >= 0x30A0u && cp <= 0x30FFu) ||  // Katakana
         (cp >= 0x31F0u && cp <= 0x31FFu) ||  // Katakana Phonetic Extensions
         (cp >= 0x4E00u && cp <= 0x9FFFu) ||  // CJK Unified Ideographs
         (cp >= 0x3400u && cp <= 0x4DBFu);    // CJK Extension A
}

// Defense-in-depth gate before any remote inference request (Primary or
// Fallback): allow only fullwidth Japanese readings (ignoring internal
// __MOZC_ZENZ_PROTECTED_<n>__ placeholders) and reject any halfwidth/ASCII
// input such as passwords or credit card numbers.
bool IsAllowedRemoteReading(std::string_view zenz_prompt) {
  const ParsedZenzPrompt parsed = ParseZenzPrompt(zenz_prompt);
  const std::string_view reading = parsed.reading_katakana;
  if (reading.empty()) {
    return false;
  }
  bool has_japanese = false;
  size_t pos = 0;
  while (pos < reading.size()) {
    if (TrySkipProtectedPlaceholder(reading, &pos)) {
      continue;
    }
    uint32_t cp = 0;
    if (!DecodeUtf8Codepoint(reading, &pos, &cp)) {
      return false;
    }
    if (IsHalfwidthCodepoint(cp)) {
      return false;
    }
    if (IsJapaneseScriptCodepoint(cp)) {
      has_japanese = true;
    }
  }
  return has_japanese;
}

}  // namespace

PosixZenzBackend CreateOpenAiTwoStageBackend(
    ZenzBackendConfig config,
    std::shared_ptr<FallbackApiKeyProvider> key_provider,
    OpenAiPostFn post_fn,
    std::shared_ptr<FallbackApiKeyProvider> primary_key_provider) {
  return [config = std::move(config),
          key_provider = std::move(key_provider),
          post_fn = std::move(post_fn),
          primary_key_provider = std::move(primary_key_provider)](
             const PosixZenzRequest& request) -> PosixZenzResponse {
    if (!post_fn) {
      PosixZenzResponse err;
      err.status = ::mozc::zenz::kZenzWireStatusError;
      err.debug = "openai_post_fn_missing";
      return err;
    }

    if (!IsAllowedRemoteReading(request.prompt)) {
      PosixZenzResponse err;
      err.status = ::mozc::zenz::kZenzWireStatusError;
      err.debug = "blocked_halfwidth_input";
      return err;
    }

    // Stage 1: Primary (default: Sarashina API sarashina3-nano).
    if (config.primary.enabled && !config.primary.endpoint.empty()) {
      std::string primary_api_key;
      if (primary_key_provider != nullptr) {
        if (const std::optional<std::string> key =
                primary_key_provider->GetApiKey();
            key.has_value()) {
          primary_api_key = *key;
        }
      }
      if (primary_api_key.empty()) {
        primary_api_key = ReadOptionalEnv(config.primary.api_key_env);
      }
      const bool primary_missing_https_key =
          primary_api_key.empty() &&
          config.primary.endpoint.rfind("https://", 0) == 0;
      if (!primary_missing_https_key) {
        OpenAiHttpRequest primary_req;
        primary_req.endpoint = config.primary.endpoint;
        primary_req.model = config.primary.model;
        primary_req.api_key = std::move(primary_api_key);
        primary_req.zenz_prompt = request.prompt;
        primary_req.max_tokens = config.max_tokens;
        primary_req.timeout_msec = config.primary.timeout_msec;
        primary_req.max_output_chars = request.max_output_chars;
        primary_req.cancellation_fd = request.peer_fd;

        OpenAiHttpResponse primary_resp = post_fn(primary_req);
        if (primary_resp.status == OpenAiHttpStatus::kCancelled) {
          return ToPosixResponse(std::move(primary_resp), "primary");
        }
        if (primary_resp.status == OpenAiHttpStatus::kOk &&
            !primary_resp.value.empty()) {
          return ToPosixResponse(std::move(primary_resp), "primary");
        }
      }
    }

    // Stage 2: Fallback (default: OpenAI ChatGPT gpt-5-luna).
    if (!config.fallback.enabled || config.fallback.endpoint.empty()) {
      PosixZenzResponse err;
      err.status = ::mozc::zenz::kZenzWireStatusError;
      err.debug = "no_enabled_openai_backend";
      return err;
    }

    std::string api_key;
    if (key_provider != nullptr) {
      if (const std::optional<std::string> key = key_provider->GetApiKey();
          key.has_value()) {
        api_key = *key;
      }
    }
    if (api_key.empty() &&
        config.fallback.endpoint.rfind("https://", 0) == 0) {
      PosixZenzResponse err;
      err.status = ::mozc::zenz::kZenzWireStatusError;
      err.debug = "fallback_missing_api_key";
      return err;
    }

    OpenAiHttpRequest fallback_req;
    fallback_req.endpoint = config.fallback.endpoint;
    fallback_req.model = config.fallback.model;
    fallback_req.api_key = std::move(api_key);
    fallback_req.zenz_prompt = request.prompt;
    fallback_req.max_tokens = config.max_tokens;
    fallback_req.timeout_msec = config.fallback.timeout_msec;
    fallback_req.max_output_chars = request.max_output_chars;
    fallback_req.cancellation_fd = request.peer_fd;

    return ToPosixResponse(post_fn(fallback_req), "fallback");
  };
}

}  // namespace zenz_scorer
}  // namespace mozc
