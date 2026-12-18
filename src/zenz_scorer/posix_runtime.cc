#include "zenz_scorer/posix_runtime.h"

#if defined(_WIN32)
#error "posix_runtime.cc must not be built on Windows"
#endif

#include <memory>
#include <string>
#include <utility>

#include "zenz/zenz_wire_protocol.h"
#include "zenz_scorer/llama_backend.h"
#include "zenz_scorer/openai_backend.h"
#include "zenz_scorer/posix_server.h"

namespace mozc {
namespace zenz_scorer {
namespace {

constexpr int kMinimumNPredict = 4;
constexpr int kMaximumNPredict = 256;

PosixZenzResponse ChildUnavailableResponse() {
  PosixZenzResponse response;
  response.status = ::mozc::zenz::kZenzWireStatusError;
  response.debug = "llama_server_not_running";
  return response;
}

}  // namespace

PosixScorerRuntime::PosixScorerRuntime(PosixScorerRuntimeOptions options)
    : options_(std::move(options)), llama_process_(options_.llama_server) {}

PosixScorerRuntime::~PosixScorerRuntime() { Stop(); }

bool PosixScorerRuntime::Start(std::string* error) {
  if (error == nullptr) {
    return false;
  }
  error->clear();

  if (server_ != nullptr || llama_process_.running()) {
    *error = "already_started";
    return false;
  }
  if (options_.n_predict < kMinimumNPredict ||
      options_.n_predict > kMaximumNPredict) {
    *error = "invalid_n_predict";
    return false;
  }

  if (options_.backend_config.mode == ScorerBackendMode::kOpenAi) {
    primary_key_provider_ = std::make_shared<FallbackApiKeyProvider>(
        KeychainConfig{"mozkey-zenz-primary", ""},
        options_.backend_config.primary.api_key_env, "sarashina");
    if (options_.backend_config.primary.enabled ||
        options_.backend_config.manual.enabled) {
      primary_key_provider_->GetApiKey(/*retry_if_empty=*/true);
    }

    key_provider_ = std::make_shared<FallbackApiKeyProvider>(
        options_.backend_config.keychain,
        options_.backend_config.fallback.api_key_env, "openai");
    if (options_.backend_config.fallback.enabled) {
      key_provider_->GetApiKey(/*retry_if_empty=*/true);
    }

    PosixZenzBackend openai_backend = CreateOpenAiTwoStageBackend(
        options_.backend_config, key_provider_, PostOpenAiChatCompletion,
        primary_key_provider_);
    server_ = std::make_unique<PosixZenzScorerServer>(
        options_.socket_path, std::move(openai_backend));
    if (!server_->Start(error)) {
      server_.reset();
      primary_key_provider_.reset();
      key_provider_.reset();
      return false;
    }
    return true;
  }

  const bool manual_configured =
      options_.backend_config.manual.enabled &&
      !options_.backend_config.manual.endpoint.empty();

  std::string llama_error;
  llama_started_ = llama_process_.Start(&llama_error);
  if (!llama_started_) {
    if (!manual_configured) {
      *error = std::move(llama_error);
      return false;
    }
    llama_process_.Stop();
  }

  PosixZenzBackend manual_backend;
  if (manual_configured) {
    primary_key_provider_ = std::make_shared<FallbackApiKeyProvider>(
        KeychainConfig{"mozkey-zenz-primary", ""},
        options_.backend_config.manual.api_key_env, "sarashina");
    primary_key_provider_->GetApiKey(/*retry_if_empty=*/true);
    manual_backend = CreateOpenAiTwoStageBackend(
        options_.backend_config, /*key_provider=*/nullptr,
        PostOpenAiChatCompletion, primary_key_provider_);
  }

  PosixZenzBackend http_backend;
  if (llama_started_) {
    LlamaBackendOptions backend_options;
    backend_options.port = llama_process_.port();
    backend_options.api_key = llama_process_.api_key();
    backend_options.n_predict = options_.n_predict;
    http_backend = CreateLlamaHttpBackend(std::move(backend_options));
  }

  server_ = std::make_unique<PosixZenzScorerServer>(
      options_.socket_path,
      [this, http_backend = std::move(http_backend),
       manual_backend = std::move(manual_backend)](
          const PosixZenzRequest& request) mutable -> PosixZenzResponse {
        if ((request.manual || request.translate_to_english) &&
            manual_backend) {
          return manual_backend(request);
        }
        if (!llama_started_ || !http_backend || !llama_process_.running()) {
          return ChildUnavailableResponse();
        }
        return http_backend(request);
      });

  if (!server_->Start(error)) {
    server_.reset();
    primary_key_provider_.reset();
    llama_process_.Stop();
    llama_started_ = false;
    return false;
  }
  return true;
}

bool PosixScorerRuntime::ServeOne(int timeout_msec, std::string* error) {
  if (error == nullptr) {
    return false;
  }
  error->clear();

  if (server_ == nullptr) {
    *error = "not_started";
    return false;
  }
  if (options_.backend_config.mode == ScorerBackendMode::kLlamaServer &&
      llama_started_ && !llama_process_.running()) {
    *error = "llama_server_exited";
    return false;
  }
  return server_->ServeOne(timeout_msec, error);
}

void PosixScorerRuntime::Stop() {
  // Remove the public-facing socket before stopping the child so no new
  // requests can enter while the localhost backend is shutting down.
  server_.reset();
  primary_key_provider_.reset();
  key_provider_.reset();
  llama_process_.Stop();
  llama_started_ = false;
}

bool PosixScorerRuntime::running() {
  if (server_ == nullptr) {
    return false;
  }
  if (options_.backend_config.mode == ScorerBackendMode::kOpenAi) {
    return true;
  }
  return !llama_started_ || llama_process_.running();
}

}  // namespace zenz_scorer
}  // namespace mozc
