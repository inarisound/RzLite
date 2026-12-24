// Model Context Protocol server: RzLite.exe --mcp, JSON-RPC over stdin/stdout.
// That process only translates; the running tray app does the work and is reached through a named pipe.
#pragma once
#include <memory>
#include <string>
#include "api.h"

namespace rz {

int runMcp();                       // the --mcp process

class PipeServer {                  // inside the tray app
public:
    PipeServer();
    ~PipeServer();
    void start(ApiHost host);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

// One JSON-RPC message in, the reply out (empty for notifications). `call` runs a tool. Exposed for tests.
std::string handleRpc(const std::string& line, const std::function<ApiResult(const std::string&, const J&)>& call);

} // namespace rz
