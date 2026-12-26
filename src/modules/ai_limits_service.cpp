#include "modules/ai_limits_service.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/theme.h"

#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <unordered_map>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace {

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const { return h; }
    bool valid() const { return h != nullptr; }
};

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string UrlEncodeForm(const std::string& s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::wstring GetEnvVarW(const wchar_t* name) {
    DWORD len = GetEnvironmentVariableW(name, nullptr, 0);
    if (len <= 1) return {};
    std::wstring val(len - 1, L'\0');
    GetEnvironmentVariableW(name, val.data(), len);
    return val;
}

bool ReadFileUtf8(const std::wstring& path, std::string& out) {
    out.clear();
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return !out.empty();
}

std::wstring CurrentTimeHHMM() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[16];
    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
    return buf;
}

int64_t NowEpochSeconds() {
    return static_cast<int64_t>(std::time(nullptr));
}

bool HttpRequestHttps(const std::wstring& method,
                      const std::wstring& host,
                      const std::wstring& pathAndQuery,
                      const std::wstring& extraHeaders,
                      const std::string& body,
                      DWORD& outStatus,
                      std::string& outBody,
                      DWORD timeoutMs = 10000) {
    outStatus = 0;
    outBody.clear();

    HINTERNET rawSession = WinHttpOpen(L"WinCustomizer-AiLimits/1.0",
                                       WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!rawSession) {
        rawSession = WinHttpOpen(L"WinCustomizer-AiLimits/1.0",
                                 WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    WinHttpHandle hSession(rawSession);
    if (!hSession.valid()) return false;

    WinHttpSetTimeouts(hSession, static_cast<int>(timeoutMs), static_cast<int>(timeoutMs),
                       static_cast<int>(timeoutMs), static_cast<int>(timeoutMs));
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }

    WinHttpHandle hConnect(WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect.valid()) return false;

    WinHttpHandle hRequest(WinHttpOpenRequest(hConnect, method.c_str(), pathAndQuery.c_str(),
                                              nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE));
    if (!hRequest.valid()) return false;

    const void* reqData = body.empty() ? WINHTTP_NO_REQUEST_DATA : static_cast<const void*>(body.data());
    DWORD reqLen = static_cast<DWORD>(body.size());
    const wchar_t* hdrPtr = extraHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extraHeaders.c_str();
    DWORD hdrLen = extraHeaders.empty() ? 0 : static_cast<DWORD>(-1);

    if (!WinHttpSendRequest(hRequest, hdrPtr, hdrLen, const_cast<void*>(reqData), reqLen, reqLen, 0)) {
        return false;
    }
    if (!WinHttpReceiveResponse(hRequest, nullptr)) return false;

    DWORD statusSize = sizeof(outStatus);
    if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }

    constexpr size_t kMaxBytes = 512 * 1024;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
        if (outBody.size() + avail > kMaxBytes) break;
        size_t oldSz = outBody.size();
        outBody.resize(oldSz + avail);
        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest, outBody.data() + oldSz, avail, &readBytes) || readBytes == 0) {
            outBody.resize(oldSz);
            break;
        }
        outBody.resize(oldSz + readBytes);
    }
    return true;
}

// Lightweight JSON helpers
size_t SkipWs(const std::string& s, size_t pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) ++pos;
    return pos;
}

std::string DecodeJsonString(const std::string& json, size_t startQuotePos, size_t* outEndPos = nullptr) {
    if (startQuotePos >= json.size() || json[startQuotePos] != '"') return {};
    std::string res;
    size_t i = startQuotePos + 1;
    while (i < json.size()) {
        char c = json[i++];
        if (c == '"') {
            if (outEndPos) *outEndPos = i;
            return res;
        }
        if (c == '\\' && i < json.size()) {
            char esc = json[i++];
            switch (esc) {
            case '"': res.push_back('"'); break;
            case '\\': res.push_back('\\'); break;
            case '/': res.push_back('/'); break;
            case 'b': res.push_back('\b'); break;
            case 'f': res.push_back('\f'); break;
            case 'n': res.push_back('\n'); break;
            case 'r': res.push_back('\r'); break;
            case 't': res.push_back('\t'); break;
            case 'u':
                if (i + 4 <= json.size()) {
                    unsigned int cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        char h = json[i + k];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                    }
                    i += 4;
                    if (cp < 0x80) {
                        res.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        res.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        res.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        res.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        res.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        res.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                }
                break;
            default: res.push_back(esc); break;
            }
        } else {
            res.push_back(c);
        }
    }
    if (outEndPos) *outEndPos = i;
    return res;
}

size_t FindMatchingBracket(const std::string& json, size_t openPos, char openCh, char closeCh) {
    if (openPos >= json.size() || json[openPos] != openCh) return std::string::npos;
    int depth = 0;
    bool inStr = false;
    for (size_t i = openPos; i < json.size(); ++i) {
        char c = json[i];
        if (inStr) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == openCh) ++depth;
        else if (c == closeCh) {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

bool FindJsonValuePos(const std::string& json, const std::string& key, size_t& outValPos, size_t searchFrom = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = searchFrom;
    while (pos < json.size()) {
        pos = json.find(needle, pos);
        if (pos == std::string::npos) return false;
        size_t afterKey = SkipWs(json, pos + needle.size());
        if (afterKey < json.size() && json[afterKey] == ':') {
            outValPos = SkipWs(json, afterKey + 1);
            return outValPos < json.size();
        }
        pos += needle.size();
    }
    return false;
}

bool ExtractJsonString(const std::string& json, const std::string& key, std::string& outVal, size_t searchFrom = 0) {
    size_t valPos = 0;
    if (!FindJsonValuePos(json, key, valPos, searchFrom)) return false;
    if (json[valPos] != '"') return false;
    outVal = DecodeJsonString(json, valPos);
    return true;
}

bool ExtractJsonNumber(const std::string& json, const std::string& key, double& outVal, size_t searchFrom = 0) {
    size_t valPos = 0;
    if (!FindJsonValuePos(json, key, valPos, searchFrom)) return false;
    if (json[valPos] == 'n' || json[valPos] == '"') return false;
    const char* start = json.c_str() + valPos;
    char* endPtr = nullptr;
    double v = std::strtod(start, &endPtr);
    if (endPtr == start) return false;
    outVal = v;
    return true;
}

bool ExtractJsonObject(const std::string& json, const std::string& key, std::string& outObj, size_t searchFrom = 0) {
    size_t valPos = 0;
    if (!FindJsonValuePos(json, key, valPos, searchFrom)) return false;
    if (json[valPos] != '{') return false;
    size_t endPos = FindMatchingBracket(json, valPos, '{', '}');
    if (endPos == std::string::npos) return false;
    outObj = json.substr(valPos, endPos - valPos + 1);
    return true;
}

bool ExtractJsonArray(const std::string& json, const std::string& key, std::string& outArr, size_t searchFrom = 0) {
    size_t valPos = 0;
    if (!FindJsonValuePos(json, key, valPos, searchFrom)) return false;
    if (json[valPos] != '[') return false;
    size_t endPos = FindMatchingBracket(json, valPos, '[', ']');
    if (endPos == std::string::npos) return false;
    outArr = json.substr(valPos, endPos - valPos + 1);
    return true;
}

// Parse ISO-8601 UTC timestamp like "2026-05-23T02:48:06Z" or "2026-05-23T02:48:06.123Z" -> Unix epoch seconds
int64_t ParseIso8601UtcEpoch(const std::string& iso) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
    if (sscanf_s(iso.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sc) < 6) {
        return 0;
    }
    std::tm t{};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = sc;
    time_t epoch = _mkgmtime(&t);
    return (epoch > 0) ? static_cast<int64_t>(epoch) : 0;
}

std::wstring FormatWindowLabel(int64_t windowSec, bool isSecondary) {
    if (windowSec >= 25 * 86400) {
        int days = static_cast<int>(std::lround(windowSec / 86400.0));
        wchar_t buf[32];
        swprintf_s(buf, L"%d%s", days, Loc(L"d Limit", L"g Limit"));
        return buf;
    }
    if (windowSec >= 86400) {
        int days = static_cast<int>(std::lround(windowSec / 86400.0));
        wchar_t buf[32];
        swprintf_s(buf, L"%d%s", days, Loc(L"d Limit", L"g Limit"));
        return buf;
    }
    if (windowSec >= 3600) {
        int hrs = static_cast<int>(std::lround(windowSec / 3600.0));
        wchar_t buf[32];
        swprintf_s(buf, L"%d%s", hrs, Loc(L"h Limit", L"s Limit"));
        return buf;
    }
    return isSecondary ? Loc(L"Secondary Limit", L"İkincil Limit") : Loc(L"Primary Limit", L"Birincil Limit");
}

std::wstring PrettyPlanName(const std::string& raw) {
    if (raw.empty()) return {};
    std::wstring w = Utf8ToWide(raw);
    if (!w.empty()) {
        w[0] = static_cast<wchar_t>(towupper(w[0]));
    }
    return w;
}

std::wstring PrettyGeminiModelName(const std::string& modelId) {
    if (modelId.empty()) return L"Gemini";
    std::string s = modelId;
    // Strip "-preview" suffix for cleaner display
    const std::string prev = "-preview";
    if (s.size() > prev.size() && s.compare(s.size() - prev.size(), prev.size(), prev) == 0) {
        s.erase(s.size() - prev.size());
    }
    // Strip "gemini-" prefix if followed by version
    if (s.rfind("gemini-", 0) == 0) {
        s = s.substr(7);
    }
    // Replace '-' with ' ' and title-case words
    std::wstring out;
    bool capNext = true;
    for (char c : s) {
        if (c == '-' || c == '_') {
            out.push_back(L' ');
            capNext = true;
        } else {
            wchar_t wc = static_cast<wchar_t>(static_cast<unsigned char>(c));
            out.push_back(capNext ? static_cast<wchar_t>(towupper(wc)) : wc);
            capNext = false;
        }
    }
    return L"Gemini " + out;
}

bool RunCommandCaptureStdout(const std::wstring& cmdLine, std::string& outStdout, DWORD timeoutMs = 10000) {
    outStdout.clear();
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmdLine;
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (!ok) {
        CloseHandle(hRead);
        return false;
    }

    ULONGLONG startTick = GetTickCount64();
    char buf[4096];
    constexpr size_t kMaxBytes = 256 * 1024;
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
            DWORD got = 0;
            if (ReadFile(hRead, buf, toRead, &got, nullptr) && got > 0) {
                if (outStdout.size() + got <= kMaxBytes) {
                    outStdout.append(buf, got);
                }
            }
            continue;
        }
        DWORD waitRes = WaitForSingleObject(pi.hProcess, 25);
        if (waitRes == WAIT_OBJECT_0) {
            // Drain any remaining buffered bytes
            DWORD got = 0;
            while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
                if (outStdout.size() + got <= kMaxBytes) {
                    outStdout.append(buf, got);
                }
            }
            break;
        }
        if (GetTickCount64() - startTick >= timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            CloseHandle(hRead);
            return false;
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);
    return exitCode == 0 && !outStdout.empty();
}

std::wstring ResolveAgyExecutable() {
    std::wstring userProfile = GetEnvVarW(L"USERPROFILE");
    if (!userProfile.empty()) {
        std::wstring candidate = userProfile + L"\\.gemini\\bin\\agy.exe";
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return L"\"" + candidate + L"\"";
        }
    }
    return L"agy.exe";
}

std::wstring GetCodexProfilesDir() {
    std::wstring dir = AppConfig::GetConfigDir() + L"\\ai_accounts\\codex";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::wstring SanitizeProfileFilename(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t c : raw) {
        if (c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' ||
            c == L'"' || c == L'<' || c == L'>' || c == L'|') {
            out.push_back(L'_');
        } else if (c >= 32) {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    while (!out.empty() && out.front() == L' ') out.erase(out.begin());
    return out;
}

bool TryFetchAntigravityGeminiQuota(AiProviderQuota& out) {
    std::wstring agyPath = ResolveAgyExecutable();

    std::string jsonOut;
    if (!RunCommandCaptureStdout(agyPath + L" usage --json", jsonOut, 10000)) {
        return false;
    }

    // Find JSON object start in case any banner line preceded it
    size_t jsonStart = jsonOut.find('{');
    if (jsonStart == std::string::npos) return false;
    std::string payload = jsonOut.substr(jsonStart);

    std::string groupsArr;
    if (!ExtractJsonArray(payload, "groups", groupsArr)) return false;

    AiQuotaBucket fiveHourBucket{};
    bool hasFiveHour = false;
    AiQuotaBucket weeklyBucket{};
    bool hasWeekly = false;
    std::vector<AiQuotaBucket> otherBuckets;

    size_t pos = 0;
    while (pos < groupsArr.size()) {
        size_t objStart = groupsArr.find('{', pos);
        if (objStart == std::string::npos) break;
        size_t objEnd = FindMatchingBracket(groupsArr, objStart, '{', '}');
        if (objEnd == std::string::npos) break;
        std::string groupObj = groupsArr.substr(objStart, objEnd - objStart + 1);
        pos = objEnd + 1;

        std::string groupName;
        ExtractJsonString(groupObj, "name", groupName);
        if (groupName.find("Gemini") == std::string::npos) continue;

        std::string bucketsArr;
        if (!ExtractJsonArray(groupObj, "buckets", bucketsArr)) continue;

        size_t bpos = 0;
        while (bpos < bucketsArr.size()) {
            size_t bStart = bucketsArr.find('{', bpos);
            if (bStart == std::string::npos) break;
            size_t bEnd = FindMatchingBracket(bucketsArr, bStart, '{', '}');
            if (bEnd == std::string::npos) break;
            std::string bObj = bucketsArr.substr(bStart, bEnd - bStart + 1);
            bpos = bEnd + 1;

            double remFrac = -1.0;
            if (!ExtractJsonNumber(bObj, "remaining_fraction", remFrac)) continue;
            std::string winStr, nameStr, resetIso;
            ExtractJsonString(bObj, "window", winStr);
            ExtractJsonString(bObj, "name", nameStr);
            ExtractJsonString(bObj, "reset_time", resetIso);

            AiQuotaBucket b;
            b.remainingPct = std::clamp(static_cast<int>(std::lround(remFrac * 100.0)), 0, 100);
            b.resetAtEpochSec = resetIso.empty() ? 0 : ParseIso8601UtcEpoch(resetIso);

            if (winStr == "5h") {
                b.label = Loc(L"5h Limit", L"5 Saatlik Limit");
                b.windowKind = AiQuotaWindowKind::FiveHour;
                fiveHourBucket = std::move(b);
                hasFiveHour = true;
            } else if (winStr == "weekly") {
                b.label = Loc(L"Weekly Limit", L"Haftalık Limit");
                b.windowKind = AiQuotaWindowKind::Weekly;
                weeklyBucket = std::move(b);
                hasWeekly = true;
            } else {
                b.label = Utf8ToWide(nameStr.empty() ? winStr : nameStr);
                b.windowKind = AiQuotaWindowKind::Other;
                otherBuckets.push_back(std::move(b));
            }
        }
        break;
    }

    if (!hasFiveHour && !hasWeekly && otherBuckets.empty()) return false;

    out = AiProviderQuota{};
    out.available = true;
    out.planLabel = L"Antigravity";
    if (hasFiveHour) out.buckets.push_back(std::move(fiveHourBucket));
    if (hasWeekly) out.buckets.push_back(std::move(weeklyBucket));
    for (auto& b : otherBuckets) out.buckets.push_back(std::move(b));

    // Headline summary: lowest remaining % across active windows
    int minPct = 100;
    int64_t earliestReset = 0;
    for (const auto& b : out.buckets) {
        if (b.remainingPct >= 0 && b.remainingPct < minPct) {
            minPct = b.remainingPct;
        }
        if (b.resetAtEpochSec > 0 && (earliestReset == 0 || b.resetAtEpochSec < earliestReset)) {
            earliestReset = b.resetAtEpochSec;
        }
    }
    out.summaryRemainingPct = minPct;
    out.nextResetEpochSec = earliestReset;
    out.updatedAt = CurrentTimeHHMM();

    // Also fetch signed-in Google email via `agy login --status`
    std::string statusOut;
    if (RunCommandCaptureStdout(agyPath + L" login --status", statusOut, 5000)) {
        const std::string prefix = "Signed in as ";
        size_t p = statusOut.find(prefix);
        if (p != std::string::npos) {
            size_t s = p + prefix.size();
            size_t e = statusOut.find_first_of(" \r\n(", s);
            std::string email = (e == std::string::npos) ? statusOut.substr(s) : statusOut.substr(s, e - s);
            if (email.find('@') != std::string::npos) {
                out.accountEmail = Utf8ToWide(email);
            }
        }
    }
    return true;
}

bool TryFindGeminiOAuthClient(std::string& outClientId, std::string& outClientSecret) {
    outClientId.clear();
    outClientSecret.clear();

    // 1. Check explicit environment variables first
    std::wstring envId = GetEnvVarW(L"GEMINI_OAUTH_CLIENT_ID");
    std::wstring envSec = GetEnvVarW(L"GEMINI_OAUTH_CLIENT_SECRET");
    if (!envId.empty() && !envSec.empty()) {
        int n1 = WideCharToMultiByte(CP_UTF8, 0, envId.data(), static_cast<int>(envId.size()), nullptr, 0, nullptr, nullptr);
        int n2 = WideCharToMultiByte(CP_UTF8, 0, envSec.data(), static_cast<int>(envSec.size()), nullptr, 0, nullptr, nullptr);
        outClientId.resize(static_cast<size_t>(n1));
        outClientSecret.resize(static_cast<size_t>(n2));
        WideCharToMultiByte(CP_UTF8, 0, envId.data(), static_cast<int>(envId.size()), outClientId.data(), n1, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, envSec.data(), static_cast<int>(envSec.size()), outClientSecret.data(), n2, nullptr, nullptr);
        return true;
    }

    // 2. Look for Gemini CLI's installed oauth2.js in standard global node paths
    std::wstring appData = GetEnvVarW(L"APPDATA");
    std::wstring localAppData = GetEnvVarW(L"LOCALAPPDATA");
    std::vector<std::wstring> candidateFiles;
    if (!appData.empty()) {
        candidateFiles.push_back(appData + L"\\npm\\node_modules\\@google\\gemini-cli\\node_modules\\@google\\gemini-cli-core\\dist\\src\\code_assist\\oauth2.js");
        candidateFiles.push_back(appData + L"\\npm\\node_modules\\@google\\gemini-cli-core\\dist\\src\\code_assist\\oauth2.js");
        candidateFiles.push_back(appData + L"\\npm\\node_modules\\@google\\gemini-cli\\bundle\\gemini.js");
    }
    if (!localAppData.empty()) {
        candidateFiles.push_back(localAppData + L"\\pnpm\\global\\5\\node_modules\\@google\\gemini-cli-core\\dist\\src\\code_assist\\oauth2.js");
    }

    auto extractConst = [](const std::string& content, const std::string& varName) -> std::string {
        size_t p = content.find(varName);
        if (p == std::string::npos) return {};
        size_t eq = content.find('=', p + varName.size());
        if (eq == std::string::npos || eq - p > 40) return {};
        size_t q = eq + 1;
        while (q < content.size() && (content[q] == ' ' || content[q] == '\t')) ++q;
        if (q >= content.size() || (content[q] != '\'' && content[q] != '"')) return {};
        char quote = content[q];
        size_t end = content.find(quote, q + 1);
        if (end == std::string::npos || end - q > 256) return {};
        return content.substr(q + 1, end - q - 1);
    };

    for (const auto& filePath : candidateFiles) {
        std::string txt;
        if (!ReadFileUtf8(filePath, txt)) continue;
        std::string cid = extractConst(txt, "OAUTH_CLIENT_ID");
        std::string csec = extractConst(txt, "OAUTH_CLIENT_SECRET");
        if (!cid.empty() && !csec.empty()) {
            outClientId = cid;
            outClientSecret = csec;
            return true;
        }
    }
    return false;
}

} // namespace

AiLimitsService& AiLimitsService::Instance() {
    static AiLimitsService inst;
    return inst;
}

void AiLimitsService::SetNotifyTarget(HWND hwnd, UINT msg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_notifyHwnd = hwnd;
    m_notifyMsg = msg;
}

AiLimitsData AiLimitsService::GetData() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_data;
}

void AiLimitsService::NotifyUpdated() {
    HWND target = nullptr;
    UINT msg = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        target = m_notifyHwnd;
        msg = m_notifyMsg;
    }
    if (target && msg && IsWindow(target)) {
        PostMessageW(target, msg, 0, 0);
    }
}

void AiLimitsService::RefreshAsync(bool force) {
    ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_requestInFlight) return;
        if (!force && m_lastFetchTick != 0 && (now - m_lastFetchTick) < 120000ULL) {
            return;
        }
        m_requestInFlight = true;
        m_data.gemini.loading = true;
        m_data.gpt.loading = true;
    }
    NotifyUpdated();

    std::thread([this]() {
        AiProviderQuota gptQuota;
        AiProviderQuota geminiQuota;
        FetchGptQuota(gptQuota);
        FetchGeminiQuota(geminiQuota);

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_data.gpt = std::move(gptQuota);
            m_data.gemini = std::move(geminiQuota);
            m_lastFetchTick = GetTickCount64();
            m_requestInFlight = false;
        }
        NotifyUpdated();
    }).detach();
}

void AiLimitsService::FetchGptQuota(AiProviderQuota& out) {
    out = AiProviderQuota{};
    out.loading = false;

    std::wstring userProfile = GetEnvVarW(L"USERPROFILE");
    if (userProfile.empty()) {
        out.authMissing = true;
        out.errorMsg = Loc(L"Codex CLI auth not found", L"Codex CLI oturumu bulunamadı");
        return;
    }

    std::string authJson;
    if (!ReadFileUtf8(userProfile + L"\\.codex\\auth.json", authJson)) {
        out.authMissing = true;
        out.errorMsg = Loc(L"Sign in via 'codex' CLI", L"'codex' CLI ile giriş yapın");
        return;
    }

    std::string tokensObj;
    if (!ExtractJsonObject(authJson, "tokens", tokensObj)) {
        tokensObj = authJson;
    }

    std::string accessToken, refreshToken, accountId;
    ExtractJsonString(tokensObj, "access_token", accessToken);
    ExtractJsonString(tokensObj, "refresh_token", refreshToken);
    ExtractJsonString(tokensObj, "account_id", accountId);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_cachedCodexAccessToken.empty()) {
            accessToken = m_cachedCodexAccessToken;
        }
    }

    if (accessToken.empty()) {
        out.authMissing = true;
        out.errorMsg = Loc(L"Codex token missing", L"Codex token bulunamadı");
        return;
    }

    auto callUsage = [&](const std::string& tok, DWORD& status, std::string& body) -> bool {
        std::wstring hdrs = L"Authorization: Bearer " + Utf8ToWide(tok) + L"\r\nAccept: application/json\r\n";
        if (!accountId.empty()) {
            hdrs += L"ChatGPT-Account-Id: " + Utf8ToWide(accountId) + L"\r\n";
        }
        return HttpRequestHttps(L"GET", L"chatgpt.com", L"/backend-api/wham/usage", hdrs, "", status, body);
    };

    DWORD status = 0;
    std::string body;
    bool ok = callUsage(accessToken, status, body);

    // Auto-refresh Codex OAuth token on 401
    if (ok && status == 401 && !refreshToken.empty()) {
        std::string form = "grant_type=refresh_token&refresh_token=" + UrlEncodeForm(refreshToken) +
                           "&client_id=app_EMoamEEZ73f0CkXaXp7hrann";
        DWORD rStatus = 0;
        std::string rBody;
        if (HttpRequestHttps(L"POST", L"auth.openai.com", L"/oauth/token",
                             L"Content-Type: application/x-www-form-urlencoded\r\nAccept: application/json\r\n",
                             form, rStatus, rBody) && rStatus >= 200 && rStatus < 300) {
            std::string newTok;
            if (ExtractJsonString(rBody, "access_token", newTok) && !newTok.empty()) {
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_cachedCodexAccessToken = newTok;
                }
                ok = callUsage(newTok, status, body);
            }
        }
    }

    if (!ok) {
        out.errorMsg = Loc(L"Network error", L"Bağlantı hatası");
        return;
    }
    if (status == 401 || status == 403) {
        out.authExpired = true;
        out.errorMsg = Loc(L"Session expired — run 'codex'", L"Oturum doldu — 'codex' çalıştırın");
        return;
    }
    if (status < 200 || status >= 300 || body.empty()) {
        out.errorMsg = Loc(L"Failed to fetch GPT limits", L"GPT limitleri alınamadı");
        return;
    }

    std::string planType;
    if (ExtractJsonString(body, "plan_type", planType)) {
        out.planLabel = PrettyPlanName(planType);
    }
    std::string emailStr;
    if (ExtractJsonString(body, "email", emailStr) && !emailStr.empty()) {
        out.accountEmail = Utf8ToWide(emailStr);
    }

    std::string rlObj;
    if (!ExtractJsonObject(body, "rate_limit", rlObj)) {
        out.errorMsg = Loc(L"No rate limit data", L"Limit verisi bulunamadı");
        return;
    }

    auto parseWindow = [&](const std::string& parent, const std::string& key, bool isSecondary) {
        std::string winObj;
        if (!ExtractJsonObject(parent, key, winObj)) return;
        double usedPct = 0.0;
        if (!ExtractJsonNumber(winObj, "used_percent", usedPct)) return;
        double winSec = 0.0;
        ExtractJsonNumber(winObj, "limit_window_seconds", winSec);
        double resetAt = 0.0;
        double resetAfter = 0.0;
        ExtractJsonNumber(winObj, "reset_at", resetAt);
        ExtractJsonNumber(winObj, "reset_after_seconds", resetAfter);

        AiQuotaBucket b;
        int64_t winSecInt = static_cast<int64_t>(winSec);
        b.label = FormatWindowLabel(winSecInt, isSecondary);
        if (winSecInt >= 5 * 86400 || (winSecInt == 0 && isSecondary)) {
            b.windowKind = AiQuotaWindowKind::Weekly;
        } else if ((winSecInt > 0 && winSecInt <= 12 * 3600) || (winSecInt == 0 && !isSecondary)) {
            b.windowKind = AiQuotaWindowKind::FiveHour;
        } else {
            b.windowKind = AiQuotaWindowKind::Other;
        }
        b.remainingPct = std::clamp(static_cast<int>(std::lround(100.0 - usedPct)), 0, 100);
        if (resetAt > 0.0) {
            b.resetAtEpochSec = static_cast<int64_t>(resetAt);
        } else if (resetAfter > 0.0) {
            b.resetAtEpochSec = NowEpochSeconds() + static_cast<int64_t>(resetAfter);
        }
        out.buckets.push_back(std::move(b));
    };

    parseWindow(rlObj, "primary_window", false);
    parseWindow(rlObj, "secondary_window", true);

    if (out.buckets.empty()) {
        out.errorMsg = Loc(L"No active quota windows", L"Aktif limit penceresi yok");
        return;
    }

    out.available = true;
    out.summaryRemainingPct = out.buckets[0].remainingPct;
    out.nextResetEpochSec = out.buckets[0].resetAtEpochSec;
    out.updatedAt = CurrentTimeHHMM();
}

void AiLimitsService::FetchGeminiQuota(AiProviderQuota& out) {
    out = AiProviderQuota{};
    out.loading = false;

    // 1. Primary: Official Antigravity CLI (`agy usage --json`)
    if (TryFetchAntigravityGeminiQuota(out)) {
        return;
    }

    // 2. Fallback: Legacy Gemini CLI OAuth credentials
    std::wstring userProfile = GetEnvVarW(L"USERPROFILE");
    if (userProfile.empty()) {
        out.authMissing = true;
        out.errorMsg = Loc(L"Gemini CLI auth not found", L"Gemini CLI oturumu bulunamadı");
        return;
    }

    std::string credsJson;
    if (!ReadFileUtf8(userProfile + L"\\.gemini\\oauth_creds.json", credsJson)) {
        out.authMissing = true;
        out.errorMsg = Loc(L"Sign in via 'gemini' CLI", L"'gemini' CLI ile giriş yapın");
        return;
    }

    std::string accessToken, refreshToken;
    double expiryDateMs = 0.0;
    ExtractJsonString(credsJson, "access_token", accessToken);
    ExtractJsonString(credsJson, "refresh_token", refreshToken);
    ExtractJsonNumber(credsJson, "expiry_date", expiryDateMs);

    int64_t nowMs = NowEpochSeconds() * 1000LL;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_cachedGeminiAccessToken.empty() && m_cachedGeminiExpiryMs > nowMs + 60000LL) {
            accessToken = m_cachedGeminiAccessToken;
            expiryDateMs = static_cast<double>(m_cachedGeminiExpiryMs);
        }
    }

    auto tryRefreshGemini = [&]() -> bool {
        if (refreshToken.empty()) return false;
        std::string cid, csec;
        if (!TryFindGeminiOAuthClient(cid, csec)) return false;
        std::string form = "client_id=" + UrlEncodeForm(cid) +
                           "&client_secret=" + UrlEncodeForm(csec) +
                           "&refresh_token=" + UrlEncodeForm(refreshToken) +
                           "&grant_type=refresh_token";
        DWORD rStatus = 0;
        std::string rBody;
        if (!HttpRequestHttps(L"POST", L"oauth2.googleapis.com", L"/token",
                              L"Content-Type: application/x-www-form-urlencoded\r\nAccept: application/json\r\n",
                              form, rStatus, rBody) || rStatus < 200 || rStatus >= 300) {
            return false;
        }
        std::string newTok;
        double expiresIn = 3500.0;
        if (!ExtractJsonString(rBody, "access_token", newTok) || newTok.empty()) return false;
        ExtractJsonNumber(rBody, "expires_in", expiresIn);
        accessToken = newTok;
        int64_t newExpMs = NowEpochSeconds() * 1000LL + static_cast<int64_t>(expiresIn * 1000.0);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_cachedGeminiAccessToken = newTok;
            m_cachedGeminiExpiryMs = newExpMs;
        }
        return true;
    };

    if (accessToken.empty() || (expiryDateMs > 0.0 && static_cast<int64_t>(expiryDateMs) <= nowMs + 30000LL)) {
        if (!tryRefreshGemini() && accessToken.empty()) {
            out.authExpired = true;
            out.errorMsg = Loc(L"Session expired — run 'gemini'", L"Oturum doldu — 'gemini' çalıştırın");
            return;
        }
    }

    auto callLoadAndQuota = [&](const std::string& tok, DWORD& status, std::string& loadBodyOut, std::string& quotaBodyOut) -> bool {
        std::wstring hdrs = L"Authorization: Bearer " + Utf8ToWide(tok) + L"\r\nContent-Type: application/json\r\nAccept: application/json\r\n";
        std::string loadReq = R"({"metadata":{"ideType":"GEMINI_CLI","platform":"PLATFORM_UNSPECIFIED","pluginType":"GEMINI"}})";
        DWORD loadStatus = 0;
        if (!HttpRequestHttps(L"POST", L"cloudcode-pa.googleapis.com", L"/v1internal:loadCodeAssist",
                              hdrs, loadReq, loadStatus, loadBodyOut)) {
            return false;
        }
        if (loadStatus == 401 || loadStatus == 403) {
            status = loadStatus;
            return true;
        }

        std::string proj;
        if (loadStatus >= 200 && loadStatus < 300) {
            ExtractJsonString(loadBodyOut, "cloudaicompanionProject", proj);
        }

        std::string qReq = proj.empty() ? "{}" : ("{\"project\":\"" + proj + "\"}");
        return HttpRequestHttps(L"POST", L"cloudcode-pa.googleapis.com", L"/v1internal:retrieveUserQuota",
                                hdrs, qReq, status, quotaBodyOut);
    };

    DWORD status = 0;
    std::string loadBody, quotaBody;
    bool ok = callLoadAndQuota(accessToken, status, loadBody, quotaBody);

    if (ok && status == 401 && tryRefreshGemini()) {
        ok = callLoadAndQuota(accessToken, status, loadBody, quotaBody);
    }

    if (!ok) {
        out.errorMsg = Loc(L"Network error", L"Bağlantı hatası");
        return;
    }
    if (status == 401 || status == 403) {
        out.authExpired = true;
        out.errorMsg = Loc(L"Session expired — run 'gemini'", L"Oturum doldu — 'gemini' çalıştırın");
        return;
    }
    if (status < 200 || status >= 300 || quotaBody.empty()) {
        out.errorMsg = Loc(L"Failed to fetch Gemini limits", L"Gemini limitleri alınamadı");
        return;
    }

    // Extract tier name if present
    std::string tierObj;
    if (ExtractJsonObject(loadBody, "currentTier", tierObj)) {
        std::string tierName;
        if (ExtractJsonString(tierObj, "name", tierName) && !tierName.empty()) {
            out.planLabel = Utf8ToWide(tierName);
        }
    }

    std::string bucketsArr;
    if (!ExtractJsonArray(quotaBody, "buckets", bucketsArr)) {
        out.errorMsg = Loc(L"No quota buckets found", L"Kota bilgisi bulunamadı");
        return;
    }

    // Parse each bucket object inside buckets[]
    std::unordered_map<std::string, size_t> seenModels;
    size_t pos = 0;
    while (pos < bucketsArr.size()) {
        size_t objStart = bucketsArr.find('{', pos);
        if (objStart == std::string::npos) break;
        size_t objEnd = FindMatchingBracket(bucketsArr, objStart, '{', '}');
        if (objEnd == std::string::npos) break;
        std::string obj = bucketsArr.substr(objStart, objEnd - objStart + 1);
        pos = objEnd + 1;

        std::string modelId;
        double remFrac = -1.0;
        std::string resetIso;
        ExtractJsonString(obj, "modelId", modelId);
        if (!ExtractJsonNumber(obj, "remainingFraction", remFrac)) continue;
        ExtractJsonString(obj, "resetTime", resetIso);

        int pct = std::clamp(static_cast<int>(std::lround(remFrac * 100.0)), 0, 100);
        int64_t resetEpoch = resetIso.empty() ? 0 : ParseIso8601UtcEpoch(resetIso);

        std::string key = modelId.empty() ? "default" : modelId;
        auto it = seenModels.find(key);
        if (it != seenModels.end()) {
            auto& existing = out.buckets[it->second];
            if (pct < existing.remainingPct) {
                existing.remainingPct = pct;
                if (resetEpoch > 0) existing.resetAtEpochSec = resetEpoch;
            }
        } else {
            seenModels[key] = out.buckets.size();
            AiQuotaBucket b;
            b.label = PrettyGeminiModelName(modelId);
            b.remainingPct = pct;
            b.resetAtEpochSec = resetEpoch;
            out.buckets.push_back(std::move(b));
        }
    }

    if (out.buckets.empty()) {
        out.errorMsg = Loc(L"No quota buckets found", L"Kota bilgisi bulunamadı");
        return;
    }

    // Sort buckets: lowest remaining % first so constrained models are immediately visible
    std::stable_sort(out.buckets.begin(), out.buckets.end(), [](const AiQuotaBucket& a, const AiQuotaBucket& b) {
        return a.remainingPct < b.remainingPct;
    });

    out.available = true;
    out.summaryRemainingPct = out.buckets[0].remainingPct;
    out.nextResetEpochSec = out.buckets[0].resetAtEpochSec;
    out.updatedAt = CurrentTimeHHMM();
}

std::vector<std::wstring> AiLimitsService::ListCodexProfiles() const {
    std::vector<std::wstring> result;
    std::wstring dir = GetCodexProfilesDir();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() == L".json") {
            result.push_back(entry.path().stem().wstring());
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

bool AiLimitsService::SaveCurrentCodexProfile(const std::wstring& labelOverride) {
    std::wstring userProfile = GetEnvVarW(L"USERPROFILE");
    if (userProfile.empty()) return false;
    std::filesystem::path src = std::filesystem::path(userProfile) / L".codex" / L"auth.json";
    std::error_code ec;
    if (!std::filesystem::exists(src, ec)) return false;

    std::wstring name = labelOverride;
    if (name.empty()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        name = m_data.gpt.accountEmail;
    }
    name = SanitizeProfileFilename(name);
    if (name.empty()) name = L"codex-account";

    std::filesystem::path dst = std::filesystem::path(GetCodexProfilesDir()) / (name + L".json");
    return std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
}

bool AiLimitsService::SwitchCodexProfile(const std::wstring& profileName) {
    std::wstring userProfile = GetEnvVarW(L"USERPROFILE");
    if (userProfile.empty()) return false;
    std::wstring safeName = SanitizeProfileFilename(profileName);
    if (safeName.empty()) return false;

    std::filesystem::path src = std::filesystem::path(GetCodexProfilesDir()) / (safeName + L".json");
    std::filesystem::path dst = std::filesystem::path(userProfile) / L".codex" / L"auth.json";
    std::error_code ec;
    if (!std::filesystem::exists(src, ec)) return false;

    // Auto-backup current account before switching if we know its email
    {
        std::wstring curEmail;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            curEmail = m_data.gpt.accountEmail;
        }
        if (!curEmail.empty() && _wcsicmp(curEmail.c_str(), safeName.c_str()) != 0 && std::filesystem::exists(dst, ec)) {
            std::filesystem::path bak = std::filesystem::path(GetCodexProfilesDir()) / (SanitizeProfileFilename(curEmail) + L".json");
            std::filesystem::copy_file(dst, bak, std::filesystem::copy_options::overwrite_existing, ec);
        }
    }

    if (!std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cachedCodexAccessToken.clear();
    }
    RefreshAsync(true);
    return true;
}

bool AiLimitsService::DeleteCodexProfile(const std::wstring& profileName) {
    std::wstring safeName = SanitizeProfileFilename(profileName);
    if (safeName.empty()) return false;
    std::filesystem::path p = std::filesystem::path(GetCodexProfilesDir()) / (safeName + L".json");
    std::error_code ec;
    return std::filesystem::remove(p, ec);
}

void AiLimitsService::LaunchCodexLogin() {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"cmd.exe /k codex login";
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

void AiLimitsService::SwitchAntigravityAccountAsync() {
    std::thread([this]() {
        std::wstring agyPath = ResolveAgyExecutable();
        std::string tmp;
        RunCommandCaptureStdout(agyPath + L" logout", tmp, 15000);
        // Official `agy login` opens the user's browser for Google account selection
        RunCommandCaptureStdout(agyPath + L" login", tmp, 180000);
        RefreshAsync(true);
    }).detach();
}

int AiLimitsService::GetDisplayRemainingPct(const AiProviderQuota& q, int windowMode) {
    if (!q.available) return -1;
    AiQuotaWindowKind target = (windowMode == 1) ? AiQuotaWindowKind::Weekly : AiQuotaWindowKind::FiveHour;
    for (const auto& b : q.buckets) {
        if (b.windowKind == target && b.remainingPct >= 0) {
            return b.remainingPct;
        }
    }
    if (q.summaryRemainingPct >= 0) return q.summaryRemainingPct;
    for (const auto& b : q.buckets) {
        if (b.remainingPct >= 0) return b.remainingPct;
    }
    return -1;
}

std::wstring AiLimitsService::FormatCountdown(int64_t resetAtEpochSec) {
    if (resetAtEpochSec <= 0) return L"--";
    int64_t diff = resetAtEpochSec - NowEpochSeconds();
    if (diff <= 0) return Loc(L"Resetting...", L"Yenileniyor...");
    if (diff < 60) return Loc(L"<1m", L"<1dk");

    int64_t totalMins = diff / 60;
    int64_t days = totalMins / (60 * 24);
    int64_t hours = (totalMins / 60) % 24;
    int64_t mins = totalMins % 60;

    wchar_t buf[48];
    if (days > 0) {
        swprintf_s(buf, L"%lld%s %lld%s",
                   static_cast<long long>(days), Loc(L"d", L"g"),
                   static_cast<long long>(hours), Loc(L"h", L"s"));
    } else if (hours > 0) {
        swprintf_s(buf, L"%lld%s %lld%s",
                   static_cast<long long>(hours), Loc(L"h", L"s"),
                   static_cast<long long>(mins), Loc(L"m", L"dk"));
    } else {
        swprintf_s(buf, L"%lld%s",
                   static_cast<long long>(mins), Loc(L"m", L"dk"));
    }
    return buf;
}

D2D1_COLOR_F AiLimitsService::ColorForRemainingPct(int pct) {
    if (pct < 0) return Theme::TextMuted;
    if (pct >= 50) return D2D1::ColorF(0.20f, 0.83f, 0.55f, 1.0f); // Emerald Green
    if (pct >= 20) return D2D1::ColorF(0.96f, 0.68f, 0.20f, 1.0f); // Amber
    return D2D1::ColorF(0.94f, 0.32f, 0.34f, 1.0f);                // Red
}

void AiLimitsService::DrawGeminiIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect) {
    auto* rt = d2d.Target();
    auto* fac = D2DRenderer::Factory();
    if (!rt || !fac) return;

    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f;
    float r = std::min(rect.right - rect.left, rect.bottom - rect.top) * 0.48f;
    float inner = r * 0.28f;

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(fac->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;

    // 4-point Gemini sparkle star using quadratic beziers
    sink->BeginFigure(D2D1::Point2F(cx, cy - r), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx + inner, cy - inner), D2D1::Point2F(cx + r, cy)));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx + inner, cy + inner), D2D1::Point2F(cx, cy + r)));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx - inner, cy + inner), D2D1::Point2F(cx - r, cy)));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx - inner, cy - inner), D2D1::Point2F(cx, cy - r)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();

    ComPtr<ID2D1SolidColorBrush> br;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0.45f, 0.68f, 1.0f, 1.0f), &br)) && br) {
        rt->FillGeometry(geo.Get(), br.Get());
    }
}

void AiLimitsService::DrawGptIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect) {
    auto* rt = d2d.Target();
    auto* fac = D2DRenderer::Factory();
    if (!rt || !fac) return;

    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f;
    float r = std::min(rect.right - rect.left, rect.bottom - rect.top) * 0.44f;

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(fac->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;

    // Clean hexagonal ring + inner dot (OpenAI / GPT emblem style)
    constexpr float kPi = 3.14159265f;
    for (int i = 0; i < 6; ++i) {
        float ang = (static_cast<float>(i) * 60.0f - 30.0f) * (kPi / 180.0f);
        D2D1_POINT_2F pt = D2D1::Point2F(cx + r * std::cos(ang), cy + r * std::sin(ang));
        if (i == 0) sink->BeginFigure(pt, D2D1_FIGURE_BEGIN_HOLLOW);
        else sink->AddLine(pt);
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();

    ComPtr<ID2D1SolidColorBrush> br;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0.20f, 0.83f, 0.60f, 1.0f), &br)) && br) {
        rt->DrawGeometry(geo.Get(), br.Get(), std::max(1.4f, r * 0.28f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.24f, r * 0.24f), br.Get());
    }
}
