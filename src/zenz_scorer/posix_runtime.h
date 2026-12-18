#ifndef MOZC_ZENZ_SCORER_POSIX_RUNTIME_H_
#define MOZC_ZENZ_SCORER_POSIX_RUNTIME_H_

#include <memory>
#include <string>

#include "zenz_scorer/llama_server_process.h"
#include "zenz_scorer/zenz_backend_config.h"

namespace mozc {
namespace zenz_scorer {

class PosixZenzScorerServer;

struct PosixScorerRuntimeOptions {
  std::string socket_path;
  LlamaServerProcessOptions llama_server;
  ZenzBackendConfig backend_config;
  int n_predict = 64;

  PosixScorerRuntimeOptions() {
    backend_config = DefaultZenzBackendConfig();
    backend_config.mode = ScorerBackendMode::kLlamaServer;
  }
};

// Owns the complete macOS scorer runtime: the private Unix-domain socket
// listener and one authenticated localhost llama-server child process.
class PosixScorerRuntime final {
 public:
  explicit PosixScorerRuntime(PosixScorerRuntimeOptions options);
  ~PosixScorerRuntime();

  PosixScorerRuntime(const PosixScorerRuntime&) = delete;
  PosixScorerRuntime& operator=(const PosixScorerRuntime&) = delete;

  bool Start(std::string* error);

  // Waits for at most |timeout_msec| and serves one ZNZ1 client.  A timeout is
  // a successful no-op.  False indicates a fatal listener or child-process
  // failure.
  bool ServeOne(int timeout_msec, std::string* error);

  void Stop();
  bool running();

 private:
  PosixScorerRuntimeOptions options_;
  LlamaServerProcess llama_process_;
  bool llama_started_ = false;
  std::shared_ptr<FallbackApiKeyProvider> primary_key_provider_;
  std::shared_ptr<FallbackApiKeyProvider> key_provider_;
  std::unique_ptr<PosixZenzScorerServer> server_;
};

}  // namespace zenz_scorer
}  // namespace mozc

#endif  // MOZC_ZENZ_SCORER_POSIX_RUNTIME_H_
