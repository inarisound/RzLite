#include "mcp.h"
#include <windows.h>
#include <sddl.h>
#include <thread>

namespace rz {

static const char* kVersions[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
static constexpr DWORD kMax = 1u << 20;

static std::wstring pipeName() {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return L"\\\\.\\pipe\\RzLite." + std::to_wstring(session);
}

std::string handleRpc(const std::string& line, const std::function<ApiResult(const std::string&, const J&)>& call) {
    J m;
    auto error = [](const std::string& id, int code, const char* text) { return "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"error\":{\"code\":" + std::to_string(code) + ",\"message\":" + quote(std::string(text)) + "}}"; };
    if (!parseJson(line, m)) return error("null", -32700, "Parse error");
    if (m.t == J::Arr) {                                        // batches: allowed by protocol 2025-03-26
        std::string all;
        for (auto& x : m.arr) { std::string r = x.t == J::Arr ? "" : handleRpc(dump(x), call); if (!r.empty()) all += (all.empty() ? "" : ",") + r; }
        return all.empty() ? "" : "[" + all + "]";
    }
    const J& idv = m["id"];
    std::string id = idv.t == J::Num || idv.t == J::Str ? dump(idv) : "null", method = m["method"].str;
    if (m.t != J::Obj || method.empty()) return m.obj.count("result") || m.obj.count("error") ? "" : error(id, -32600, "Invalid request");
    if (!m.obj.count("id")) return "";                          // notification
    auto ok = [&](const std::string& r) { return "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":" + r + "}"; };
    const J& p = m["params"];
    if (method == "initialize") {
        std::string v = kVersions[0];
        for (auto k : kVersions) if (p["protocolVersion"].str == k) v = k;
        return ok("{\"protocolVersion\":" + quote(v) + ",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"rzlite\",\"title\":\"RzLite mouse control\",\"version\":\"1.2.0\"},"
                  "\"instructions\":\"Controls the user's Razer Basilisk V3 Pro 35K and Viper V4 Pro through the RzLite tray app. Call get_status first. Changes are saved and reach a sleeping mouse when it wakes up.\"}");
    }
    if (method == "ping") return ok("{}");
    if (method == "tools/list") return ok("{\"tools\":" + toolList() + "}");
    if (method == "tools/call") {
        if (p["name"].t != J::Str) return error(id, -32602, "Missing tool name");
        ApiResult r = call(p["name"].str, p["arguments"]);
        return ok("{\"content\":[{\"type\":\"text\",\"text\":" + quote(r.text) + "}]" + (r.error ? "" : ",\"structuredContent\":" + r.text) + ",\"isError\":" + (r.error ? "true" : "false") + "}");
    }
    return error(id, -32601, "Method not found");
}

// ---- pipe between the --mcp process and the tray app: 4 byte length, then UTF-8 JSON ----
static bool transfer(HANDLE h, void* data, DWORD n, bool write, HANDLE stop, DWORD ms) {
    auto* p = (uint8_t*)data;
    while (n) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD got = 0;
        BOOL ok = write ? WriteFile(h, p, n, nullptr, &ov) : ReadFile(h, p, n, nullptr, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            HANDLE w[] = {ov.hEvent, stop};
            if (WaitForMultipleObjects(stop ? 2 : 1, w, FALSE, ms) != WAIT_OBJECT_0) CancelIoEx(h, &ov);
            ok = TRUE;
        }
        ok = ok && GetOverlappedResult(h, &ov, &got, TRUE);
        CloseHandle(ov.hEvent);
        if (!ok || !got) return false;
        p += got;
        n -= got;
    }
    return true;
}
static bool sendMsg(HANDLE h, const std::string& s, HANDLE stop) {
    DWORD n = (DWORD)s.size();
    return transfer(h, &n, 4, true, stop, 5000) && (!n || transfer(h, (void*)s.data(), n, true, stop, 5000));
}
static bool recvMsg(HANDLE h, std::string& s, HANDLE stop, DWORD ms) {
    DWORD n = 0;
    if (!transfer(h, &n, 4, false, stop, ms) || n > kMax) return false;
    s.resize(n);
    return !n || transfer(h, &s[0], n, false, stop, ms);
}

struct PipeServer::Impl {
    ApiHost host;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread th;
    void run() {
        // Only this Windows user; no access over the network.
        PSECURITY_DESCRIPTOR sd = nullptr;
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1, &sd, nullptr);
        SECURITY_ATTRIBUTES sa{sizeof sa, sd, FALSE};
        while (WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) {
            HANDLE p = CreateNamedPipeW(pipeName().c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, sd ? &sa : nullptr);
            if (p == INVALID_HANDLE_VALUE) { if (WaitForSingleObject(stop, 5000) == WAIT_OBJECT_0) break; continue; }
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            BOOL ok = ConnectNamedPipe(p, &ov);
            DWORD e = GetLastError(), n = 0;
            if (!ok && e == ERROR_IO_PENDING) {
                HANDLE w[] = {ov.hEvent, stop};
                if (WaitForMultipleObjects(2, w, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(p, &ov);
                ok = GetOverlappedResult(p, &ov, &n, TRUE);
            } else ok = ok || e == ERROR_PIPE_CONNECTED;
            std::string req;
            J j;
            if (ok && recvMsg(p, req, stop, 3000)) {            // one request per connection: a stuck client cannot block others for long
                ApiResult r{"Bad request", true};
                if (parseJson(req, j)) r = callTool(host, j["name"].str, j["arguments"]);
                if (sendMsg(p, (r.error ? "1" : "0") + r.text, stop)) FlushFileBuffers(p);
            }
            DisconnectNamedPipe(p);
            CloseHandle(p);
            CloseHandle(ov.hEvent);
        }
        if (sd) LocalFree(sd);
    }
};

PipeServer::PipeServer() = default;
PipeServer::~PipeServer() { stop(); }

void PipeServer::start(ApiHost host) {
    if (d_) return;
    d_ = std::make_unique<Impl>();
    d_->host = std::move(host);
    d_->th = std::thread([p = d_.get()] { p->run(); });
}
void PipeServer::stop() {
    if (!d_) return;
    SetEvent(d_->stop);
    d_->th.join();
    CloseHandle(d_->stop);
    d_.reset();
}

static HANDLE openPipe(DWORD waitMs) {
    ULONGLONG end = GetTickCount64() + waitMs;
    for (;;) {
        HANDLE h = CreateFileW(pipeName().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (h != INVALID_HANDLE_VALUE || GetTickCount64() >= end) return h;
        Sleep(50);
    }
}
static void startTray() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --tray";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    // Detached, so the tray app outlives the agent that started it.
    if (!CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
static ApiResult forward(const std::string& name, const J& args) {
    HANDLE h = openPipe(300);
    if (h == INVALID_HANDLE_VALUE) {
        if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\RzLite.SingleInstance")) {
            CloseHandle(m);
            h = openPipe(3000);
            if (h == INVALID_HANDLE_VALUE) return {"RzLite is running but does not accept agents. Turn on \"Let AI agents control the mice\" in its settings.", true};
        } else { startTray(); h = openPipe(8000); }
    }
    if (h == INVALID_HANDLE_VALUE) return {"RzLite could not be started.", true};
    std::string r;
    bool ok = sendMsg(h, "{\"name\":" + quote(name) + ",\"arguments\":" + dump(args) + "}", nullptr) && recvMsg(h, r, nullptr, 10000) && !r.empty();
    CloseHandle(h);
    if (!ok) return {"RzLite did not answer.", true};
    return {r.substr(1), r[0] == '1'};
}

int runMcp() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE || !out || out == INVALID_HANDLE_VALUE) return 1;
    std::string buf;
    char chunk[8192];
    DWORD n = 0;
    while (ReadFile(in, chunk, sizeof chunk, &n, nullptr) && n) {
        buf.append(chunk, n);
        size_t at;
        while ((at = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, at);
            buf.erase(0, at + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::string r = handleRpc(line, forward);
            if (r.empty()) continue;
            r += '\n';
            for (size_t done = 0; done < r.size();) {
                DWORD w = 0;
                if (!WriteFile(out, r.data() + done, (DWORD)(r.size() - done), &w, nullptr) || !w) return 0;
                done += w;
            }
        }
        if (buf.size() > kMax) return 1;
    }
    return 0;
}

} // namespace rz
