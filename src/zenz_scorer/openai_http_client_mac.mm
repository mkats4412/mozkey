#import <Foundation/Foundation.h>

#include "zenz_scorer/openai_http_client.h"

#include <poll.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>

#include "zenz_scorer/openai_prompt_adapter.h"

namespace mozc {
namespace zenz_scorer {
namespace {

constexpr uint32_t kMinTimeoutMsec = 50;
constexpr uint32_t kMaxTimeoutMsec = 30000;
constexpr size_t kMaxResponseBytes = 256 * 1024;

NSURLSession* SharedScorerUrlSession() {
  static NSURLSession* session = nil;
  static dispatch_once_t once_token;
  dispatch_once(&once_token, ^{
    NSURLSessionConfiguration* config =
        [NSURLSessionConfiguration ephemeralSessionConfiguration];
    config.URLCache = nil;
    config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
    config.HTTPShouldSetCookies = NO;
    session = [NSURLSession sessionWithConfiguration:config];
  });
  return session;
}

bool IsCancellationRequested(int cancellation_fd) {
  if (cancellation_fd < 0) {
    return false;
  }
  pollfd pfd = {};
  pfd.fd = cancellation_fd;
  pfd.events = POLLIN;
  const int rc = ::poll(&pfd, 1, 0);
  return rc > 0 && pfd.revents != 0;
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

  @autoreleasepool {
    NSString* url_string =
        [[NSString alloc] initWithBytes:request.endpoint.data()
                                 length:request.endpoint.size()
                               encoding:NSUTF8StringEncoding];
    NSURL* url = url_string ? [NSURL URLWithString:url_string] : nil;
    if (url == nil || url.scheme == nil || url.host == nil) {
      response.debug = "invalid_endpoint_url";
      return response;
    }

    NSMutableURLRequest* url_request =
        [NSMutableURLRequest requestWithURL:url
                                cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                            timeoutInterval:static_cast<NSTimeInterval>(timeout_msec) /
                                            1000.0];
    [url_request setHTTPMethod:@"POST"];
    [url_request setValue:@"application/json; charset=utf-8"
       forHTTPHeaderField:@"Content-Type"];
    [url_request setValue:@"application/json" forHTTPHeaderField:@"Accept"];

    if (!request.api_key.empty()) {
      NSString* key_str =
          [[NSString alloc] initWithBytes:request.api_key.data()
                                   length:request.api_key.size()
                                 encoding:NSUTF8StringEncoding];
      if (key_str != nil) {
        NSString* auth_value =
            [NSString stringWithFormat:@"Bearer %@", key_str];
        [url_request setValue:auth_value forHTTPHeaderField:@"Authorization"];
      }
    }

    NSData* body_data = [NSData dataWithBytes:body_json.data()
                                       length:body_json.size()];
    [url_request setHTTPBody:body_data];

    __block NSData* result_data = nil;
    __block NSURLResponse* result_url_response = nil;
    __block NSError* result_error = nil;
    dispatch_semaphore_t done_sem = dispatch_semaphore_create(0);

    NSURLSessionDataTask* task = [SharedScorerUrlSession()
        dataTaskWithRequest:url_request
          completionHandler:^(NSData* data, NSURLResponse* url_resp,
                              NSError* error) {
            result_data = data;
            result_url_response = url_resp;
            result_error = error;
            dispatch_semaphore_signal(done_sem);
          }];
    [task resume];

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_msec);
    bool completed = false;
    bool cancelled = false;
    while (true) {
      if (IsCancellationRequested(request.cancellation_fd)) {
        [task cancel];
        cancelled = true;
        break;
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) {
        [task cancel];
        break;
      }
      const auto remaining_ns =
          std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now)
              .count();
      const int64_t slice_ns =
          std::min<int64_t>(remaining_ns, 20LL * 1000LL * 1000LL);
      if (dispatch_semaphore_wait(
              done_sem, dispatch_time(DISPATCH_TIME_NOW, slice_ns)) == 0) {
        completed = true;
        break;
      }
    }

    if (cancelled) {
      response.status = OpenAiHttpStatus::kCancelled;
      response.debug = "http_peer_disconnected";
      return response;
    }
    if (!completed) {
      response.status = OpenAiHttpStatus::kTimeout;
      response.debug = "http_request_timeout";
      return response;
    }

    if (result_error != nil) {
      if (result_error.code == NSURLErrorTimedOut) {
        response.status = OpenAiHttpStatus::kTimeout;
        response.debug = "http_request_timeout";
      } else {
        response.status = OpenAiHttpStatus::kError;
        response.debug = "http_transport_error_" +
                         std::to_string(static_cast<long>(result_error.code));
      }
      return response;
    }

    if ([result_url_response isKindOfClass:[NSHTTPURLResponse class]]) {
      NSHTTPURLResponse* http_resp =
          static_cast<NSHTTPURLResponse*>(result_url_response);
      response.http_status_code = static_cast<int>(http_resp.statusCode);
      if (http_resp.statusCode < 200 || http_resp.statusCode >= 300) {
        response.status = OpenAiHttpStatus::kError;
        response.debug =
            "http_status_" + std::to_string(response.http_status_code);
        return response;
      }
    }

    if (result_data == nil || result_data.length == 0) {
      response.status = OpenAiHttpStatus::kError;
      response.debug = "empty_http_body";
      return response;
    }
    if (result_data.length > kMaxResponseBytes) {
      response.status = OpenAiHttpStatus::kError;
      response.debug = "http_body_too_large";
      return response;
    }

    std::string response_json(static_cast<const char*>(result_data.bytes),
                              static_cast<size_t>(result_data.length));
    if (!ExtractChatCompletionsContent(response_json, request.max_output_chars,
                                       &response.value)) {
      response.status = OpenAiHttpStatus::kError;
      response.debug = "invalid_openai_response_json";
      return response;
    }

    response.status = OpenAiHttpStatus::kOk;
    response.debug = "ok";
    return response;
  }
}

}  // namespace zenz_scorer
}  // namespace mozc
