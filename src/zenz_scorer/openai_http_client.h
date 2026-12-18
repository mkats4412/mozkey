#ifndef MOZC_ZENZ_SCORER_OPENAI_HTTP_CLIENT_H_
#define MOZC_ZENZ_SCORER_OPENAI_HTTP_CLIENT_H_

#include <cstdint>
#include <string>

namespace mozc {
namespace zenz_scorer {

enum class OpenAiHttpStatus {
  kOk,
  kError,
  kTimeout,
  kCancelled,
};

struct OpenAiHttpRequest {
  std::string endpoint;
  std::string model;
  std::string api_key;  // Optional for local endpoints.
  std::string zenz_prompt;
  int max_tokens = 64;
  uint32_t timeout_msec = 1800;
  uint32_t max_output_chars = 256;
  // True when triggered by explicit manual full-sentence correction (Ctrl+F10).
  bool manual = false;
  // True when triggered by explicit manual Japanese-to-English conversion
  // (Ctrl+F9).
  bool translate_to_english = false;
  // Optional peer socket watched for closure (POSIX only; -1 disables).
  int cancellation_fd = -1;
};

struct OpenAiHttpResponse {
  OpenAiHttpStatus status = OpenAiHttpStatus::kError;
  std::string value;
  std::string debug;
  int http_status_code = 0;
};

// Sends one non-streaming OpenAI Chat Completions (/v1/chat/completions)
// request over HTTP or HTTPS and extracts choices[0].message.content.
OpenAiHttpResponse PostOpenAiChatCompletion(
    const OpenAiHttpRequest& request);

}  // namespace zenz_scorer
}  // namespace mozc

#endif  // MOZC_ZENZ_SCORER_OPENAI_HTTP_CLIENT_H_
