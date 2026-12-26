#include "modules/speed_test_service.h"
#include "core/i18n.h"
#include "core/theme.h"

#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <thread>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace {

constexpr wchar_t kSpeedHost[] = L"speed.cloudflare.com";
constexpr double kPi = 3.14159265358979323846;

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

HINTERNET OpenSession(DWORD timeoutMs) {
    HINTERNET h = WinHttpOpen(L"WinCustomizer-SpeedTest/1.0",
                              WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h) {
        h = WinHttpOpen(L"WinCustomizer-SpeedTest/1.0",
                        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!h) return nullptr;

    WinHttpSetTimeouts(h, static_cast<int>(timeoutMs), static_cast<int>(timeoutMs),
                       static_cast<int>(timeoutMs), static_cast<int>(timeoutMs));
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    return h;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string ExtractJsonStringField(const std::string& json, const char* key) {
    std::string pat = std::string("\"") + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return {};
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
    if (pos >= json.size() || json[pos] != '"') return {};
    pos++;
    std::string res;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') return res;
        if (c == '\\' && pos < json.size()) {
            char esc = json[pos++];
            switch (esc) {
            case '"': res.push_back('"'); break;
            case '\\': res.push_back('\\'); break;
            case '/': res.push_back('/'); break;
            case 'n': res.push_back(' '); break;
            default: res.push_back(esc); break;
            }
        } else {
            res.push_back(c);
        }
    }
    return res;
}

std::wstring CurrentTimeHHMM() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[16]{};
    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
    return buf;
}

} // namespace

SpeedTestService& SpeedTestService::Instance() {
    static SpeedTestService inst;
    return inst;
}

void SpeedTestService::SetNotifyTarget(HWND hwnd, UINT msg) {
    std::lock_guard<std::mutex> lk(m_mutex);
    m_notifyHwnd = hwnd;
    m_notifyMsg = msg;
}

SpeedTestData SpeedTestService::GetData() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_data;
}

bool SpeedTestService::IsRunning() const {
    return m_running.load(std::memory_order_acquire);
}

void SpeedTestService::NotifyUpdated(bool force) {
    HWND target = nullptr;
    UINT msg = 0;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        ULONGLONG now = GetTickCount64();
        if (!force && now - m_lastNotifyTick < 100) return;
        m_lastNotifyTick = now;
        target = m_notifyHwnd;
        msg = m_notifyMsg;
    }
    if (target && msg && IsWindow(target)) {
        PostMessageW(target, msg, 0, 0);
    }
}

void SpeedTestService::StartTestAsync() {
    bool expected = false;
    if (!m_running.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    m_cancelRequested.store(false, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.phase = SpeedTestPhase::Ping;
        m_data.running = true;
        m_data.liveMbps = 0.0;
        m_data.progress = 0.02f;
        m_data.errorMsg.clear();
        m_data.downloadSamples.clear();
        m_data.uploadSamples.clear();
        m_data.pingMs = 0.0;
        m_data.jitterMs = 0.0;
        m_data.downloadMbps = 0.0;
        m_data.uploadMbps = 0.0;
    }
    NotifyUpdated(true);

    std::thread([this]() { RunTestWorker(); }).detach();
}

void SpeedTestService::CancelTest() {
    if (!m_running.load(std::memory_order_acquire)) return;
    m_cancelRequested.store(true, std::memory_order_release);
}

bool SpeedTestService::FetchMetadata(std::wstring& outServer, std::wstring& outIsp, std::wstring& outIp) {
    WinHttpHandle hSession(OpenSession(5000));
    if (!hSession.valid()) return false;
    WinHttpHandle hConnect(WinHttpConnect(hSession, kSpeedHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect.valid()) return false;
    WinHttpHandle hReq(WinHttpOpenRequest(hConnect, L"GET", L"/meta",
                                          nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          WINHTTP_FLAG_SECURE));
    if (!hReq.valid()) return false;

    if (!WinHttpSendRequest(hReq, L"Accept: application/json\r\n", static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return false;
    if (!WinHttpReceiveResponse(hReq, nullptr)) return false;

    DWORD status = 0, sz = sizeof(status);
    if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX) ||
        status < 200 || status >= 300) {
        return false;
    }

    std::string body;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
        if (body.size() + avail > 65536) break;
        size_t oldSz = body.size();
        body.resize(oldSz + avail);
        DWORD readBytes = 0;
        if (!WinHttpReadData(hReq, body.data() + oldSz, avail, &readBytes) || readBytes == 0) {
            body.resize(oldSz);
            break;
        }
        body.resize(oldSz + readBytes);
    }

    std::string colo = ExtractJsonStringField(body, "colo");
    std::string city = ExtractJsonStringField(body, "city");
    std::string isp  = ExtractJsonStringField(body, "asOrganization");
    std::string ip   = ExtractJsonStringField(body, "clientIp");

    if (!colo.empty()) {
        outServer = L"Cloudflare (" + Utf8ToWide(colo) + L")";
    } else if (!city.empty()) {
        outServer = L"Cloudflare (" + Utf8ToWide(city) + L")";
    } else {
        outServer = L"Cloudflare";
    }
    outIsp = Utf8ToWide(isp);
    outIp = Utf8ToWide(ip);
    return true;
}

bool SpeedTestService::RunPingTest(double& outPingMs, double& outJitterMs) {
    WinHttpHandle hSession(OpenSession(6000));
    if (!hSession.valid()) return false;
    WinHttpHandle hConnect(WinHttpConnect(hSession, kSpeedHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect.valid()) return false;

    constexpr int kWarmup = 1;
    constexpr int kSamples = 6;
    std::vector<double> samples;
    samples.reserve(kSamples);

    for (int i = 0; i < kWarmup + kSamples; ++i) {
        if (m_cancelRequested.load(std::memory_order_acquire)) return false;

        wchar_t pathBuf[64]{};
        swprintf_s(pathBuf, L"/__down?bytes=0&r=%u", static_cast<unsigned int>(GetTickCount() + i * 31));
        WinHttpHandle hReq(WinHttpOpenRequest(hConnect, L"GET", pathBuf,
                                              nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE));
        if (!hReq.valid()) continue;

        auto t0 = std::chrono::steady_clock::now();
        bool ok = WinHttpSendRequest(hReq, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1),
                                     WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                  WinHttpReceiveResponse(hReq, nullptr);
        auto t1 = std::chrono::steady_clock::now();
        if (!ok) continue;

        // Drain any small response body to keep connection reusable
        DWORD avail = 0;
        char drain[256];
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, sizeof(drain));
            DWORD got = 0;
            if (!WinHttpReadData(hReq, drain, toRead, &got) || got == 0) break;
        }

        if (i >= kWarmup) {
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            samples.push_back(ms);

            // Live ping update
            double curMin = *std::min_element(samples.begin(), samples.end());
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_data.pingMs = curMin;
                m_data.progress = 0.04f + 0.14f * (static_cast<float>(samples.size()) / static_cast<float>(kSamples));
            }
            NotifyUpdated(true);
        }
    }

    if (samples.empty()) return false;

    // Median ping for stability
    std::vector<double> sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    size_t mid = sorted.size() / 2;
    outPingMs = (sorted.size() % 2 == 1)
        ? sorted[mid]
        : (sorted[mid - 1] + sorted[mid]) * 0.5;

    // Mean absolute consecutive difference = jitter
    if (samples.size() >= 2) {
        double sumDiff = 0.0;
        for (size_t i = 1; i < samples.size(); ++i) {
            sumDiff += std::abs(samples[i] - samples[i - 1]);
        }
        outJitterMs = sumDiff / static_cast<double>(samples.size() - 1);
    } else {
        outJitterMs = 0.0;
    }
    return true;
}

bool SpeedTestService::RunDownloadTest(double& outMbps) {
    constexpr int kStreams = 4;
    constexpr double kDurationSec = 5.5;
    constexpr double kWarmupSec = 0.45;

    std::atomic<uint64_t> totalBytes{0};
    std::atomic<bool> stopFlag{false};
    std::atomic<int> activeErrors{0};

    auto startTime = std::chrono::steady_clock::now();

    std::vector<std::thread> workers;
    workers.reserve(kStreams);
    for (int s = 0; s < kStreams; ++s) {
        workers.emplace_back([&, s]() {
            WinHttpHandle hSession(OpenSession(8000));
            if (!hSession.valid()) { activeErrors.fetch_add(1); return; }
            WinHttpHandle hConnect(WinHttpConnect(hSession, kSpeedHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
            if (!hConnect.valid()) { activeErrors.fetch_add(1); return; }

            std::vector<char> buf(65536);
            int round = 0;
            while (!stopFlag.load(std::memory_order_acquire) &&
                   !m_cancelRequested.load(std::memory_order_acquire)) {
                wchar_t pathBuf[96]{};
                swprintf_s(pathBuf, L"/__down?bytes=25000000&s=%d&r=%d", s, round++);
                WinHttpHandle hReq(WinHttpOpenRequest(hConnect, L"GET", pathBuf,
                                                      nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                      WINHTTP_FLAG_SECURE));
                if (!hReq.valid()) break;
                if (!WinHttpSendRequest(hReq, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1),
                                        WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) break;
                if (!WinHttpReceiveResponse(hReq, nullptr)) break;

                while (!stopFlag.load(std::memory_order_acquire) &&
                       !m_cancelRequested.load(std::memory_order_acquire)) {
                    DWORD readBytes = 0;
                    if (!WinHttpReadData(hReq, buf.data(), static_cast<DWORD>(buf.size()), &readBytes) || readBytes == 0) {
                        break;
                    }
                    totalBytes.fetch_add(readBytes, std::memory_order_relaxed);
                }
            }
        });
    }

    uint64_t warmupBytes = 0;
    bool warmupCaptured = false;
    uint64_t prevBytes = 0;
    auto prevSampleTime = startTime;
    double smoothedMbps = 0.0;

    while (!m_cancelRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(140));
        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - startTime).count();
        uint64_t curBytes = totalBytes.load(std::memory_order_relaxed);

        if (!warmupCaptured && elapsed >= kWarmupSec) {
            warmupBytes = curBytes;
            warmupCaptured = true;
        }

        double dt = std::chrono::duration<double>(now - prevSampleTime).count();
        if (dt > 0.05) {
            uint64_t deltaBytes = (curBytes >= prevBytes) ? (curBytes - prevBytes) : 0;
            double instMbps = (static_cast<double>(deltaBytes) * 8.0) / (dt * 1e6);
            smoothedMbps = (smoothedMbps <= 0.01) ? instMbps : (smoothedMbps * 0.55 + instMbps * 0.45);
            prevBytes = curBytes;
            prevSampleTime = now;

            double sustainedMbps = smoothedMbps;
            if (warmupCaptured && elapsed > kWarmupSec + 0.15) {
                uint64_t measuredBytes = (curBytes >= warmupBytes) ? (curBytes - warmupBytes) : curBytes;
                sustainedMbps = (static_cast<double>(measuredBytes) * 8.0) / ((elapsed - kWarmupSec) * 1e6);
            }

            {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_data.liveMbps = smoothedMbps;
                m_data.downloadMbps = sustainedMbps;
                m_data.progress = 0.18f + 0.41f * static_cast<float>(std::clamp(elapsed / kDurationSec, 0.0, 1.0));
                if (m_data.downloadSamples.size() < 48) {
                    m_data.downloadSamples.push_back(smoothedMbps);
                }
            }
            NotifyUpdated(false);
        }

        if (elapsed >= kDurationSec) break;
    }

    stopFlag.store(true, std::memory_order_release);
    for (auto& t : workers) {
        if (t.joinable()) t.join();
    }

    if (m_cancelRequested.load(std::memory_order_acquire)) return false;

    auto endTime = std::chrono::steady_clock::now();
    double totalElapsed = std::chrono::duration<double>(endTime - startTime).count();
    uint64_t finalBytes = totalBytes.load(std::memory_order_relaxed);
    if (finalBytes == 0 || totalElapsed <= 0.1) return false;

    if (warmupCaptured && totalElapsed > kWarmupSec + 0.25 && finalBytes > warmupBytes) {
        outMbps = (static_cast<double>(finalBytes - warmupBytes) * 8.0) / ((totalElapsed - kWarmupSec) * 1e6);
    } else {
        outMbps = (static_cast<double>(finalBytes) * 8.0) / (totalElapsed * 1e6);
    }
    return outMbps > 0.0;
}

bool SpeedTestService::RunUploadTest(double& outMbps) {
    constexpr int kStreams = 3;
    constexpr double kDurationSec = 5.0;
    constexpr double kWarmupSec = 0.45;
    constexpr DWORD kPayloadSize = 2 * 1024 * 1024; // 2 MB per POST request
    constexpr DWORD kChunkSize = 65536;             // 64 KB write chunks for smooth progress

    // Shared non-zero payload buffer (pseudo-random so proxies can't compress it)
    std::vector<uint8_t> payload(kChunkSize);
    uint32_t rng = 0x12345678u;
    for (auto& b : payload) {
        rng = rng * 1664525u + 1013904223u;
        b = static_cast<uint8_t>((rng >> 16) & 0xFF);
    }

    std::atomic<uint64_t> totalBytes{0};
    std::atomic<bool> stopFlag{false};

    auto startTime = std::chrono::steady_clock::now();

    std::vector<std::thread> workers;
    workers.reserve(kStreams);
    for (int s = 0; s < kStreams; ++s) {
        workers.emplace_back([&, s]() {
            WinHttpHandle hSession(OpenSession(8000));
            if (!hSession.valid()) return;
            WinHttpHandle hConnect(WinHttpConnect(hSession, kSpeedHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
            if (!hConnect.valid()) return;

            while (!stopFlag.load(std::memory_order_acquire) &&
                   !m_cancelRequested.load(std::memory_order_acquire)) {
                WinHttpHandle hReq(WinHttpOpenRequest(hConnect, L"POST", L"/__up",
                                                      nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                      WINHTTP_FLAG_SECURE));
                if (!hReq.valid()) break;

                if (!WinHttpSendRequest(hReq, L"Content-Type: application/octet-stream\r\n", static_cast<DWORD>(-1),
                                        WINHTTP_NO_REQUEST_DATA, 0, kPayloadSize, 0)) {
                    break;
                }

                DWORD remaining = kPayloadSize;
                bool writeOk = true;
                while (remaining > 0 &&
                       !stopFlag.load(std::memory_order_acquire) &&
                       !m_cancelRequested.load(std::memory_order_acquire)) {
                    DWORD toWrite = std::min(remaining, kChunkSize);
                    DWORD written = 0;
                    if (!WinHttpWriteData(hReq, payload.data(), toWrite, &written) || written == 0) {
                        writeOk = false;
                        break;
                    }
                    remaining -= written;
                    totalBytes.fetch_add(written, std::memory_order_relaxed);
                }

                if (!writeOk) break;
                if (remaining == 0) {
                    WinHttpReceiveResponse(hReq, nullptr);
                }
            }
        });
    }

    uint64_t warmupBytes = 0;
    bool warmupCaptured = false;
    uint64_t prevBytes = 0;
    auto prevSampleTime = startTime;
    double smoothedMbps = 0.0;

    while (!m_cancelRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(140));
        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - startTime).count();
        uint64_t curBytes = totalBytes.load(std::memory_order_relaxed);

        if (!warmupCaptured && elapsed >= kWarmupSec) {
            warmupBytes = curBytes;
            warmupCaptured = true;
        }

        double dt = std::chrono::duration<double>(now - prevSampleTime).count();
        if (dt > 0.05) {
            uint64_t deltaBytes = (curBytes >= prevBytes) ? (curBytes - prevBytes) : 0;
            double instMbps = (static_cast<double>(deltaBytes) * 8.0) / (dt * 1e6);
            smoothedMbps = (smoothedMbps <= 0.01) ? instMbps : (smoothedMbps * 0.55 + instMbps * 0.45);
            prevBytes = curBytes;
            prevSampleTime = now;

            double sustainedMbps = smoothedMbps;
            if (warmupCaptured && elapsed > kWarmupSec + 0.15) {
                uint64_t measuredBytes = (curBytes >= warmupBytes) ? (curBytes - warmupBytes) : curBytes;
                sustainedMbps = (static_cast<double>(measuredBytes) * 8.0) / ((elapsed - kWarmupSec) * 1e6);
            }

            {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_data.liveMbps = smoothedMbps;
                m_data.uploadMbps = sustainedMbps;
                m_data.progress = 0.59f + 0.40f * static_cast<float>(std::clamp(elapsed / kDurationSec, 0.0, 1.0));
                if (m_data.uploadSamples.size() < 48) {
                    m_data.uploadSamples.push_back(smoothedMbps);
                }
            }
            NotifyUpdated(false);
        }

        if (elapsed >= kDurationSec) break;
    }

    stopFlag.store(true, std::memory_order_release);
    for (auto& t : workers) {
        if (t.joinable()) t.join();
    }

    if (m_cancelRequested.load(std::memory_order_acquire)) return false;

    auto endTime = std::chrono::steady_clock::now();
    double totalElapsed = std::chrono::duration<double>(endTime - startTime).count();
    uint64_t finalBytes = totalBytes.load(std::memory_order_relaxed);
    if (finalBytes == 0 || totalElapsed <= 0.1) return false;

    if (warmupCaptured && totalElapsed > kWarmupSec + 0.25 && finalBytes > warmupBytes) {
        outMbps = (static_cast<double>(finalBytes - warmupBytes) * 8.0) / ((totalElapsed - kWarmupSec) * 1e6);
    } else {
        outMbps = (static_cast<double>(finalBytes) * 8.0) / (totalElapsed * 1e6);
    }
    return outMbps > 0.0;
}

void SpeedTestService::RunTestWorker() {
    std::wstring server, isp, ip;
    if (FetchMetadata(server, isp, ip)) {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.serverInfo = server;
        m_data.ispInfo = isp;
        m_data.clientIp = ip;
    } else {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_data.serverInfo.empty()) m_data.serverInfo = L"Cloudflare";
    }
    NotifyUpdated(true);

    double pingMs = 0.0, jitterMs = 0.0;
    if (!RunPingTest(pingMs, jitterMs)) {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.running = false;
        m_data.phase = m_cancelRequested.load() ? SpeedTestPhase::Cancelled : SpeedTestPhase::Error;
        if (!m_cancelRequested.load()) {
            m_data.errorMsg = Loc(L"Unable to reach speed test server", L"Hız testi sunucusuna ulaşılamadı");
        }
        m_running.store(false, std::memory_order_release);
        NotifyUpdated(true);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.pingMs = pingMs;
        m_data.jitterMs = jitterMs;
        m_data.phase = SpeedTestPhase::Download;
        m_data.liveMbps = 0.0;
        m_data.progress = 0.18f;
    }
    NotifyUpdated(true);

    double downMbps = 0.0;
    if (!RunDownloadTest(downMbps)) {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.running = false;
        m_data.phase = m_cancelRequested.load() ? SpeedTestPhase::Cancelled : SpeedTestPhase::Error;
        if (!m_cancelRequested.load()) {
            m_data.errorMsg = Loc(L"Download test failed", L"İndirme testi başarısız oldu");
        }
        m_running.store(false, std::memory_order_release);
        NotifyUpdated(true);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.downloadMbps = downMbps;
        m_data.phase = SpeedTestPhase::Upload;
        m_data.liveMbps = 0.0;
        m_data.progress = 0.59f;
    }
    NotifyUpdated(true);

    double upMbps = 0.0;
    if (!RunUploadTest(upMbps)) {
        if (m_cancelRequested.load()) {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_data.running = false;
            m_data.phase = SpeedTestPhase::Cancelled;
            m_running.store(false, std::memory_order_release);
            NotifyUpdated(true);
            return;
        }
        // Upload might be blocked by some strict firewalls; still preserve ping + download
        upMbps = 0.0;
    }

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_data.uploadMbps = upMbps;
        m_data.liveMbps = downMbps;
        m_data.progress = 1.0f;
        m_data.running = false;
        m_data.hasResult = true;
        m_data.phase = SpeedTestPhase::Done;
        m_data.testedAt = CurrentTimeHHMM();

        SpeedTestHistoryEntry entry;
        entry.testedAt = m_data.testedAt;
        entry.pingMs = pingMs;
        entry.downloadMbps = downMbps;
        entry.uploadMbps = upMbps;
        m_data.history.insert(m_data.history.begin(), entry);
        if (m_data.history.size() > 5) m_data.history.resize(5);
    }

    m_running.store(false, std::memory_order_release);
    NotifyUpdated(true);
}

std::wstring SpeedTestService::FormatSpeedCompact(double mbps) {
    wchar_t buf[32]{};
    if (mbps >= 1000.0) {
        swprintf_s(buf, L"%.1fG", mbps / 1000.0);
    } else if (mbps >= 100.0) {
        swprintf_s(buf, L"%.0fM", mbps);
    } else if (mbps >= 10.0) {
        swprintf_s(buf, L"%.1fM", mbps);
    } else {
        swprintf_s(buf, L"%.1fM", std::max(0.0, mbps));
    }
    return buf;
}

std::wstring SpeedTestService::FormatSpeedDetailed(double mbps) {
    wchar_t buf[32]{};
    if (mbps >= 100.0) {
        swprintf_s(buf, L"%.0f", mbps);
    } else if (mbps >= 10.0) {
        swprintf_s(buf, L"%.1f", mbps);
    } else {
        swprintf_s(buf, L"%.2f", std::max(0.0, mbps));
    }
    return buf;
}

void SpeedTestService::DrawSpeedometerIcon(D2DRenderer& d2d, const D2D1_RECT_F& rect,
                                           const D2D1_COLOR_F& arcColor, const D2D1_COLOR_F& needleColor,
                                           float needleFraction) {
    auto* rt = d2d.Target();
    auto* fac = D2DRenderer::Factory();
    if (!rt || !fac) return;

    float w = rect.right - rect.left;
    float h = rect.bottom - rect.top;
    float sz = std::min(w, h);
    if (sz < 4.0f) return;

    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f + sz * 0.08f;
    float r = sz * 0.42f;
    float stroke = std::max(1.4f, sz * 0.11f);

    // 220-degree gauge arc from 160° (bottom-left) clockwise to 380° (bottom-right)
    constexpr double kStartDeg = 155.0;
    constexpr double kSweepDeg = 230.0;
    double startRad = kStartDeg * kPi / 180.0;
    double endRad   = (kStartDeg + kSweepDeg) * kPi / 180.0;

    D2D1_POINT_2F pStart = D2D1::Point2F(cx + r * static_cast<float>(std::cos(startRad)),
                                         cy + r * static_cast<float>(std::sin(startRad)));
    D2D1_POINT_2F pEnd   = D2D1::Point2F(cx + r * static_cast<float>(std::cos(endRad)),
                                         cy + r * static_cast<float>(std::sin(endRad)));

    ComPtr<ID2D1PathGeometry> geo;
    if (SUCCEEDED(fac->CreatePathGeometry(&geo)) && geo) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            sink->BeginFigure(pStart, D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT arc{};
            arc.point = pEnd;
            arc.size = D2D1::SizeF(r, r);
            arc.rotationAngle = 0.0f;
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize = D2D1_ARC_SIZE_LARGE;
            sink->AddArc(arc);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();

            ComPtr<ID2D1StrokeStyle> roundStyle;
            D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
            fac->CreateStrokeStyle(sp, nullptr, 0, &roundStyle);
            rt->DrawGeometry(geo.Get(), d2d.Brush(arcColor), stroke, roundStyle.Get());
        }
    }

    // Needle
    float frac = std::clamp(needleFraction, 0.0f, 1.0f);
    double needleRad = (kStartDeg + kSweepDeg * frac) * kPi / 180.0;
    float needleLen = r * 0.72f;
    D2D1_POINT_2F tip = D2D1::Point2F(cx + needleLen * static_cast<float>(std::cos(needleRad)),
                                      cy + needleLen * static_cast<float>(std::sin(needleRad)));
    d2d.DrawLine(cx, cy, tip.x, tip.y, needleColor, std::max(1.3f, stroke * 0.85f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), stroke * 0.85f, stroke * 0.85f), d2d.Brush(needleColor));
}
