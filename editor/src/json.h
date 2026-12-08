// A small JSON reader / writer for the editor's project files (no third-party library).
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct Json {
    enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
    bool b = false; double n = 0; std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;          // (key order kept)
    const Json* get(const char* k) const { for (auto& kv : o) if (kv.first == k) return &kv.second; return nullptr; }
    double num(const char* k, double d) const { const Json* j = get(k); return j && j->kind == Num ? j->n : d; }
    bool boolean(const char* k, bool d) const { const Json* j = get(k); return j && j->kind == Bool ? j->b : d; }
    std::string str(const char* k, const std::string& d) const { const Json* j = get(k); return j && j->kind == Str ? j->s : d; }
};

struct JsonReader {
    const char* p; const char* e; std::string err;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
    bool lit(const char* t) { size_t n = strlen(t); if ((size_t)(e - p) >= n && !strncmp(p, t, n)) { p += n; return true; } return false; }
    bool string(std::string& out) {
        if (p >= e || *p != '"') { err = "expected a string"; return false; }
        p++;
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) {
                p++;
                char c = *p++;
                if (c == 'n') out += '\n'; else if (c == 't') out += '\t'; else if (c == 'r') out += '\r';
                else if (c == 'u' && e - p >= 4) { unsigned v = (unsigned)strtoul(std::string(p, 4).c_str(), nullptr, 16); p += 4;
                    if (v < 0x80) out += (char)v; else if (v < 0x800) { out += (char)(0xC0 | (v >> 6)); out += (char)(0x80 | (v & 63)); }
                    else { out += (char)(0xE0 | (v >> 12)); out += (char)(0x80 | ((v >> 6) & 63)); out += (char)(0x80 | (v & 63)); } }
                else out += c;
            } else out += *p++;
        }
        if (p >= e) { err = "unterminated string"; return false; }
        p++;
        return true;
    }
    bool value(Json& j) {
        ws();
        if (p >= e) { err = "unexpected end"; return false; }
        if (*p == '{') {
            j.kind = Json::Obj; p++; ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                ws(); std::string k; if (!string(k)) return false;
                ws(); if (p >= e || *p != ':') { err = "expected ':'"; return false; } p++;
                Json v; if (!value(v)) return false;
                j.o.emplace_back(k, std::move(v));
                ws(); if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == '}') { p++; return true; }
                err = "expected ',' or '}'"; return false;
            }
        }
        if (*p == '[') {
            j.kind = Json::Arr; p++; ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                Json v; if (!value(v)) return false;
                j.a.push_back(std::move(v));
                ws(); if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == ']') { p++; return true; }
                err = "expected ',' or ']'"; return false;
            }
        }
        if (*p == '"') { j.kind = Json::Str; return string(j.s); }
        if (lit("true")) { j.kind = Json::Bool; j.b = true; return true; }
        if (lit("false")) { j.kind = Json::Bool; j.b = false; return true; }
        if (lit("null")) { j.kind = Json::Null; return true; }
        char* q; j.n = strtod(p, &q);
        if (q == p) { err = "unexpected character"; return false; }
        j.kind = Json::Num; p = q; return true;
    }
};
inline bool json_parse(const std::string& text, Json& out, std::string* err) {
    JsonReader r{text.data(), text.data() + text.size(), ""};
    bool ok = r.value(out);
    if (!ok && err) *err = r.err + " at byte " + std::to_string(r.p - text.data());
    return ok;
}
inline std::string json_quote(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += c;
    }
    return o + "\"";
}
