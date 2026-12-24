// What agents can do through MCP. Independent of how the request arrives.
#pragma once
#include <functional>
#include <string>
#include "batterylog.h"
#include "json.h"
#include "model.h"
#include "session.h"

namespace rz {

struct ApiHost {
    std::function<Config()> config;
    std::function<void(const std::function<void(Config&)>&, int force)> edit;
    std::function<std::vector<DevStatus>()> status;
    std::function<std::vector<BatterySample>(int days)> battery;
};
struct ApiResult { std::string text; bool error = false; };     // text is JSON unless error

std::string toolList();                                          // JSON array for tools/list
std::string effectName(int id);
ApiResult callTool(ApiHost& host, const std::string& name, const J& args);

} // namespace rz
