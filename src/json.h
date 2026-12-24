// Small JSON reader and writer. The reader is bounds checked and never throws.
#pragma once
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace rz {

struct J {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    double num = 0;
    std::string str;
    std::vector<J> arr;
    std::map<std::string, J> obj;
    const J& operator[](const char* k) const { static const J none; auto it = obj.find(k); return it == obj.end() ? none : it->second; }
    int i(int def) const { return t == Num && num > -1e9 && num < 1e9 ? (int)num : t == Str && !str.empty() ? atoi(str.c_str()) : def; }
    bool b(bool def) const { return t == Bool || t == Num ? num != 0 : def; }
};

struct Parser {
    const char* p; const char* e; bool ok = true;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    bool lit(const char* s) { size_t n = strlen(s); if ((size_t)(e - p) < n || memcmp(p, s, n)) return ok = false; p += n; return true; }
    static void put(std::string& s, unsigned c) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
        else { s += (char)(0xF0 | c >> 18); s += (char)(0x80 | (c >> 12 & 63)); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
    }
    unsigned hex4() { unsigned v = 0; if (e - p < 4) { ok = false; return 0; } for (int k = 0; k < 4; k++) { char c = *p++; v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : (ok = false, 0)); } return v; }
    std::string str() {
        std::string s;
        if (p >= e || *p != '"') { ok = false; return s; }
        for (p++; p < e && *p != '"';) {
            if (*p != '\\') { s += *p++; continue; }
            if (++p >= e) break;
            char c = *p++;
            if (c == 'u') {
                unsigned u = hex4();
                if (u >= 0xD800 && u < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; u = 0x10000 + ((u - 0xD800) << 10) + (hex4() & 0x3FF); }
                put(s, u);
            } else s += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' || c == 'f' ? ' ' : c;
        }
        if (p >= e) ok = false; else p++;
        return s;
    }
    J value(int depth = 0) {
        J j;
        ws();
        if (p >= e || depth > 60) { ok = false; return j; }
        if (*p == '"') { j.t = J::Str; j.str = str(); }
        else if (*p == '{' || *p == '[') {
            bool o = *p++ == '{';
            j.t = o ? J::Obj : J::Arr;
            for (ws(); ok && p < e && *p != (o ? '}' : ']'); ws()) {
                std::string k;
                if (o) { k = str(); ws(); if (p >= e || *p++ != ':') { ok = false; break; } }
                J v = value(depth + 1);
                if (o) j.obj[k] = std::move(v); else j.arr.push_back(std::move(v));
                ws();
                if (p < e && *p == ',') p++; else break;
            }
            ws();
            if (p >= e || *p++ != (o ? '}' : ']')) ok = false;
        } else if (*p == 't') { lit("true"); j.t = J::Bool; j.num = 1; }
        else if (*p == 'f') { lit("false"); j.t = J::Bool; }
        else if (*p == 'n') lit("null");
        else {
            const char* s = p;
            while (p < e && strchr("+-.0123456789eE", *p) && *p) p++;
            if (p == s) { ok = false; return j; }
            j.t = J::Num;
            j.num = atof(std::string(s, p).c_str());
        }
        return j;
    }
};

inline bool parseJson(const std::string& s, J& out) {
    Parser p{s.data(), s.data() + s.size()};
    out = p.value();
    p.ws();
    return p.ok && p.p == p.e;
}

inline std::string quote(const std::string& s) {
    std::string o = "\"";
    char b[8];
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
inline std::string toUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
inline std::wstring fromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
inline std::string quote(const std::wstring& w) { return quote(toUtf8(w)); }

// Writes any parsed value back as JSON on one line.
inline std::string dump(const J& j) {
    std::string o;
    char b[40];
    switch (j.t) {
    case J::Bool: return j.num ? "true" : "false";
    case J::Num: snprintf(b, sizeof b, j.num == (double)(long long)j.num ? "%.0f" : "%.12g", j.num); return b;
    case J::Str: return quote(j.str);
    case J::Arr: o = "["; for (auto& x : j.arr) o += (o.size() > 1 ? "," : "") + dump(x); return o + "]";
    case J::Obj: o = "{"; for (auto& x : j.obj) o += (o.size() > 1 ? "," : "") + quote(x.first) + ":" + dump(x.second); return o + "}";
    default: return "null";
    }
}

} // namespace rz
