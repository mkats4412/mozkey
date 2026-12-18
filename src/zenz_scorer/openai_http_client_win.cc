#define WIN32_LEAN_AND_MEAN

// clang-format off
#include <windows.h>
#include <winhttp.h>
// clang-format on

#include "zenz_scorer/openai_http_client.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "zenz_scorer/openai_prompt_adapter.h"

#pragma comment(lib, "Winhttp.lib")

namespace mozc {
namespace zenz_scorer {
namespace {

constexpr uint32_t kMinTimeoutMsec = 50;
constexpr uint32_t kMaxTimeoutMsec = 30000;
constexpr size_t kMaxResponseBytes = 256 * 1024;

std::wstring Utf8ToWide(const std::string& utf8) {
  if (utf8.empty()) return L"";
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) return L"";
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      out.data(), needed);
  return out;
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
  const std::wstring wide_url = Utf8ToWide(request.endpoint);
  if (wide_url.empty()) {
    response.debug = "invalid_endpoint_url";
    return response;
  }

  URL_COMPONENTS components = {};
  components.dwStructSize = sizeof(components);
  wchar_t host_buf[256] = {};
  wchar_t path_buf[1024] = {};
  components.lpszHostName = host_buf;
  components.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
  components.lpszUrlPath = path_buf;
  components.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));

  if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0,
                       &components)) {
    response.debug = "invalid_endpoint_url";
    return response;
  }
  if (components.nScheme != INTERNET_SCHEME_HTTP &&
      components.nScheme != INTERNET_SCHEME_HTTPS) {
    response.debug = "unsupported_scheme";
    return response;
  }

  HINTERNET session = WinHttpOpen(
      L"MozkeyZenzScorer/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (session == nullptr) {
    response.debug = "winhttp_open_failed";
    return response;
  }

  const int t = static_cast<int>(timeout_msec);
  WinHttpSetTimeouts(session, t, t, t, t);

  HINTERNET connect = WinHttpConnect(
      session, components.lpszHostName, components.nPort, 0);
  if (connect == nullptr) {
    WinHttpCloseHandle(session);
    response.debug = "winhttp_connect_failed";
    return response;
  }

  const DWORD flags =
      (components.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
  const wchar_t* path =
      (components.dwUrlPathLength > 0) ? components.lpszUrlPath : L"/";
  HINTERNET req = WinHttpOpenRequest(
      connect, L"POST", path, nullptr, WINHTTP_NO_REFERER,
      WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (req == nullptr) {
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    response.debug = "winhttp_open_request_failed";
    return response;
  }

  std::wstring headers =
      L"Content-Type: application/json; charset=utf-8\r\n"
      L"Accept: application/json\r\n";
  if (!request.api_key.empty()) {
    headers += L"Authorization: Bearer " + Utf8ToWide(request.api_key) + L"\r\n";
  }

  const bool use_max_completion_tokens =
      request.endpoint.find("sarashina.ai") != std::string::npos;
  const std::string body_json = BuildChatCompletionsRequestJson(
      request.model, request.zenz_prompt, request.max_tokens,
      use_max_completion_tokens, request.manual, request.translate_to_english);

  BOOL ok = WinHttpSendRequest(
      req, headers.c_str(), static_cast<DWORD>(headers.size()),
      const_cast<char*>(body_json.data()),
      static_cast<DWORD>(body_json.size()),
      static_cast<DWORD>(body_json.size()), 0);
  if (!ok || !WinHttpReceiveResponse(req, nullptr)) {
    const DWORD err = GetLastError();
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (err == ERROR_WINHTTP_TIMEOUT) {
      response.status = OpenAiHttpStatus::kTimeout;
      response.debug = "http_request_timeout";
    } else {
      response.status = OpenAiHttpStatus::kError;
      response.debug = "winhttp_error_" + std::to_string(err);
    }
    return response;
  }

  DWORD status_code = 0;
  DWORD status_size = sizeof(status_code);
  WinHttpQueryHeaders(
      req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
      WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
      WINHTTP_NO_HEADER_INDEX);
  response.http_status_code = static_cast<int>(status_code);

  std::string response_body;
  DWORD available = 0;
  while (WinHttpQueryDataAvailable(req, &available) && available > 0) {
    if (response_body.size() + available > kMaxResponseBytes) {
      WinHttpCloseHandle(req);
      WinHttpCloseHandle(connect);
      WinHttpCloseHandle(session);
      response.status = OpenAiHttpStatus::kError;
      response.debug = "http_body_too_large";
      return response;
    }
    std::vector<char> chunk(available);
    DWORD read = 0;
    if (!WinHttpReadData(req, chunk.data(), available, &read) || read == 0) {
      break;
    }
    response_body.append(chunk.data(), read);
  }

  WinHttpCloseHandle(req);
  WinHttpCloseHandle(connect);
  WinHttpCloseHandle(session);

  if (status_code < 200 || status_code >= 300) {
    response.status = OpenAiHttpStatus::kError;
    response.debug = "http_status_" + std::to_string(status_code);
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
