#include "zenz_scorer/openai_http_client.h"

#include <curl/curl.h>
#include <poll.h>

#include <algorithm>
#include <cstdint>
#include <string>

#include "zenz_scorer/openai_prompt_adapter.h"

namespace mozc {
namespace zenz_scorer {
namespace {

constexpr uint32_t kMinTimeoutMsec = 50;
constexpr uint32_t kMaxTimeoutMsec = 30000;
constexpr size_t kMaxResponseBytes = 256 * 1024;

size_t WriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* buffer = static_cast<std::string*>(userdata);
  const size_t total = size * nmemb;
  if (buffer->size() + total > kMaxResponseBytes) {
    return 0;  // Abort transfer on oversized response.
  }
  buffer->append(ptr, total);
  return total;
}

int ProgressCallback(void* clientp, curl_off_t, curl_off_t, curl_off_t,
                     curl_off_t) {
  const int cancellation_fd = *static_cast<const int*>(clientp);
  if (cancellation_fd < 0) {
    return 0;
  }
  pollfd pfd = {};
  pfd.fd = cancellation_fd;
  pfd.events = POLLIN;
  if (::poll(&pfd, 1, 0) > 0 && pfd.revents != 0) {
    return 1;  // Abort curl transfer.
  }
  return 0;
}

}  // namespace

OpenAiHttpResponse PostOpenAiChatCompletion(const OpenAiHttpRequest& request) {
  OpenAiHttpResponse response;
  if (request.endpoint.empty()) {
    response.debug = "empty_endpoint";
    return response;
  }
  if (request.zenz_prompt.empty()) {
    response.debug = "empty_prompt";
    return response;
  }

  const uint32_t timeout_msec =
      std::clamp<uint32_t>(request.timeout_msec, kMinTimeoutMsec, kMaxTimeoutMsec);
  const bool use_max_completion_tokens =
      request.endpoint.find("sarashina.ai") != std::string::npos;
  const std::string body_json = BuildChatCompletionsRequestJson(
      request.model, request.zenz_prompt, request.max_tokens,
      use_max_completion_tokens, request.manual, request.translate_to_english);

  CURL* curl = curl_easy_init();
  if (curl == nullptr) {
    response.debug = "curl_init_failed";
    return response;
  }

  struct curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, "Content-Type: application/json; charset=utf-8");
  headers = curl_slist_append(headers, "Accept: application/json");
  if (!request.api_key.empty()) {
    const std::string auth = "Authorization: Bearer " + request.api_key;
    headers = curl_slist_append(headers, auth.c_str());
  }

  std::string response_body;
  int cancel_fd = request.cancellation_fd;

  curl_easy_setopt(curl, CURLOPT_URL, request.endpoint.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_json.data());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body_json.size()));
  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(timeout_msec));
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeout_msec));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  if (cancel_fd >= 0) {
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, ProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cancel_fd);
  }

  const CURLcode rc = curl_easy_perform(curl);
  long http_code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);

  response.http_status_code = static_cast<int>(http_code);
  if (rc == CURLE_ABORTED_BY_CALLBACK) {
    response.status = OpenAiHttpStatus::kCancelled;
    response.debug = "http_peer_disconnected";
    return response;
  }
  if (rc == CURLE_OPERATION_TIMEDOUT) {
    response.status = OpenAiHttpStatus::kTimeout;
    response.debug = "http_request_timeout";
    return response;
  }
  if (rc != CURLE_OK) {
    response.status = OpenAiHttpStatus::kError;
    response.debug = "curl_error_" + std::to_string(static_cast<int>(rc));
    return response;
  }
  if (http_code < 200 || http_code >= 300) {
    response.status = OpenAiHttpStatus::kError;
    response.debug = "http_status_" + std::to_string(http_code);
    return response;
  }
  if (!ExtractChatCompletionsContent(response_body, request.max_output_chars,
                                     &response.value)) {
    response.status = OpenAiHttpStatus::kError;
    response.debug = "invalid_openai_response_json";
    return response;
  }

  response.status = OpenAiHttpStatus::kOk;
  response.debug = "ok";
  return response;
}

}  // namespace zenz_scorer
}  // namespace mozc
