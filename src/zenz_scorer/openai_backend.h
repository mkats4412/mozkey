#ifndef MOZC_ZENZ_SCORER_OPENAI_BACKEND_H_
#define MOZC_ZENZ_SCORER_OPENAI_BACKEND_H_

#include <functional>
#include <memory>

#include "zenz_scorer/openai_http_client.h"
#include "zenz_scorer/posix_server.h"
#include "zenz_scorer/zenz_backend_config.h"

namespace mozc {
namespace zenz_scorer {

using OpenAiPostFn =
    std::function<OpenAiHttpResponse(const OpenAiHttpRequest&)>;

// Creates a POSIX scorer backend implementing the two-stage OpenAI-compatible
// pipeline:
//   1. If config.primary.enabled is true, query config.primary (default:
//      Sarashina API sarashina3-nano) with config.primary.timeout_msec.
//   2. If primary is disabled or fails (connect error, timeout, HTTP error,
//      empty content, missing HTTPS key) and config.fallback.enabled is true,
//      query config.fallback (default: OpenAI gpt-5-luna) using the cached API
//      key from FallbackApiKeyProvider.
PosixZenzBackend CreateOpenAiTwoStageBackend(
    ZenzBackendConfig config,
    std::shared_ptr<FallbackApiKeyProvider> key_provider,
    OpenAiPostFn post_fn = PostOpenAiChatCompletion,
    std::shared_ptr<FallbackApiKeyProvider> primary_key_provider = nullptr);

}  // namespace zenz_scorer
}  // namespace mozc

#endif  // MOZC_ZENZ_SCORER_OPENAI_BACKEND_H_
