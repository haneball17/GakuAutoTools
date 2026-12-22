// SPDX-License-Identifier: MIT
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "../include/GakuPlugin.h"
#include "../include/GakuPluginMetadata.h"
#include "../include/GakuLanguage.h"
#include "../include/GakuPaths.h"
#include "../include/GakuAutoToolsRegistry.h"
#include "../src/Config.hpp"
#include "../src/DesktopUiPanel.hpp"
#include "../src/Il2CppUiProbe.hpp"
#include "../src/JsonWriter.hpp"
#include "../src/PresentCapture.hpp"
#include "../src/ToolRegistry.hpp"
#include "../src/WindowGuard.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
    struct HookSlot
    {
        void* target{nullptr};
        void* detour{nullptr};
        void* original{nullptr};
    };

    struct RecordedMsg
    {
        UINT msg{0};
        int x{0};
        int y{0};
        WPARAM wParam{0};
        POINT spoofedCursor{};
        SHORT keyState{0};
        SHORT asyncKeyState{0};
        HWND spoofedForeground{nullptr};
        HWND spoofedWindowAtPoint{nullptr};
    };

    struct MockHostState
    {
        std::mutex logMutex;
        std::vector<std::string> logs;

        std::mutex hookMutex;
        std::vector<HookSlot> hooks;
        void* detourGetCursorPos{nullptr};
        void* detourGetKeyState{nullptr};
        void* detourGetAsyncKeyState{nullptr};
        void* detourGetMessagePos{nullptr};
        void* detourGetForegroundWindow{nullptr};
        void* detourGetActiveWindow{nullptr};
        void* detourGetFocus{nullptr};
        void* detourWindowFromPoint{nullptr};
        void* detourShowWindow{nullptr};
        void* detourSetWindowPos{nullptr};
        void* detourSetForegroundWindow{nullptr};
        int origShowWindowCalls{0};
        int lastOrigShowCmd{-1};
        int origSetWindowPosCalls{0};
        HWND lastOrigInsertAfter{nullptr};
        UINT lastOrigSwpFlags{0};
        int origSetForegroundCalls{0};

        std::mutex mtMutex;
        std::deque<std::pair<GakuTaskFn, void*>> mainThreadQueue;
        std::atomic<DWORD> unityThreadId{0};
        std::atomic<HWND> unityHwnd{nullptr};

        std::mutex msgMutex;
        std::vector<RecordedMsg> messages;

        std::mutex regMutex;
        bool hasRegistry{false};
        GakuAutoToolsRegistryV1 registry{};

        std::atomic<int> providerCalls{0};
        std::atomic<uint32_t> providerReqW{0};
        std::atomic<uint32_t> providerReqH{0};
        std::string lastMotionLoaded;
        std::atomic<int> desktopUiBindCalls{0};
        std::atomic<int> languageCalls{0};
        std::atomic<uint32_t> mockLanguage{GAKU_LANGUAGE_JAPANESE};
    };

    MockHostState g_mock;

    void MockLogWrite(void*, GakuLogLevel, const char* msg)
    {
        if (!msg) return;
        std::lock_guard<std::mutex> lock(g_mock.logMutex);
        g_mock.logs.emplace_back(msg);
    }

    GakuStatus MockDesktopUiBind(const GakuImGuiAbi*, uint32_t, GakuDesktopUiBinding*)
    {
        g_mock.desktopUiBindCalls.fetch_add(1, std::memory_order_relaxed);
        return GAKU_E_UNAVAILABLE;
    }

    GakuStatus MockGetLanguage(uint32_t outSize, GakuUiLanguageV1* output)
    {
        if (!output) return GAKU_E_INVALID_ARGUMENT;
        if (outSize < sizeof(GakuUiLanguageV1)) return GAKU_E_SIZE;
        g_mock.languageCalls.fetch_add(1, std::memory_order_relaxed);
        output->abiVersion = GAKU_LANGUAGE_VERSION;
        output->structSize = sizeof(GakuUiLanguageV1);
        output->language = g_mock.mockLanguage.load(std::memory_order_acquire);
        output->reserved = 0u;
        return GAKU_OK;
    }

    void* MockGetGameAssembly() { return nullptr; }

    GakuStatus MockMainThreadEnqueue(void*, GakuTaskFn cb, void* userData)
    {
        if (!cb) return GAKU_E_INVALID_ARGUMENT;
        std::lock_guard<std::mutex> lock(g_mock.mtMutex);
        g_mock.mainThreadQueue.emplace_back(cb, userData);
        return GAKU_OK;
    }

    uint32_t MockIsMainThread(void*)
    {
        const DWORD tid = g_mock.unityThreadId.load(std::memory_order_acquire);
        return (tid != 0 && GetCurrentThreadId() == tid) ? 1u : 0u;
    }

    BOOL WINAPI MockOrigGetCursorPos(LPPOINT pt)
    {
        if (!pt) return FALSE;
        pt->x = 999;
        pt->y = 888;
        return TRUE;
    }

    SHORT WINAPI MockOrigGetKeyState(int) { return 0; }
    SHORT WINAPI MockOrigGetAsyncKeyState(int) { return 0; }
    DWORD WINAPI MockOrigGetMessagePos() { return MAKELONG(999, 888); }
    HWND WINAPI MockOrigGetForegroundWindow() { return nullptr; }
    HWND WINAPI MockOrigGetActiveWindow() { return nullptr; }
    HWND WINAPI MockOrigGetFocus() { return nullptr; }
    HWND WINAPI MockOrigWindowFromPoint(POINT) { return nullptr; }
    BOOL WINAPI MockOrigShowWindow(HWND, int cmd)
    {
        ++g_mock.origShowWindowCalls;
        g_mock.lastOrigShowCmd = cmd;
        return TRUE;
    }
    BOOL WINAPI MockOrigShowWindowAsync(HWND, int) { return TRUE; }
    BOOL WINAPI MockOrigSetWindowPos(HWND, HWND after, int, int, int, int, UINT flags)
    {
        ++g_mock.origSetWindowPosCalls;
        g_mock.lastOrigInsertAfter = after;
        g_mock.lastOrigSwpFlags = flags;
        return TRUE;
    }
    BOOL WINAPI MockOrigSetForegroundWindow(HWND)
    {
        ++g_mock.origSetForegroundCalls;
        return TRUE;
    }
    BOOL WINAPI MockOrigBringWindowToTop(HWND) { return TRUE; }
    HWND WINAPI MockOrigSetActiveWindow(HWND hwnd) { return hwnd; }
    HRESULT STDMETHODCALLTYPE MockOrigPresent(IDXGISwapChain*, UINT, UINT) { return S_OK; }

    GakuStatus MockHookAcquire(void*, void* target, void* detour, void** original)
    {
        if (!target || !detour || !original) return GAKU_E_INVALID_ARGUMENT;
        std::lock_guard<std::mutex> lock(g_mock.hookMutex);
        for (const auto& h : g_mock.hooks)
        {
            if (h.target == target) return GAKU_E_CONFLICT;
        }
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        void* orig = reinterpret_cast<void*>(&MockOrigPresent);
        if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetCursorPos")))
        {
            g_mock.detourGetCursorPos = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetCursorPos);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetKeyState")))
        {
            g_mock.detourGetKeyState = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetKeyState);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetAsyncKeyState")))
        {
            g_mock.detourGetAsyncKeyState = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetAsyncKeyState);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetMessagePos")))
        {
            g_mock.detourGetMessagePos = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetMessagePos);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetForegroundWindow")))
        {
            g_mock.detourGetForegroundWindow = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetForegroundWindow);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetActiveWindow")))
        {
            g_mock.detourGetActiveWindow = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetActiveWindow);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "GetFocus")))
        {
            g_mock.detourGetFocus = detour;
            orig = reinterpret_cast<void*>(&MockOrigGetFocus);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "WindowFromPoint")))
        {
            g_mock.detourWindowFromPoint = detour;
            orig = reinterpret_cast<void*>(&MockOrigWindowFromPoint);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "ShowWindow")))
        {
            g_mock.detourShowWindow = detour;
            orig = reinterpret_cast<void*>(&MockOrigShowWindow);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "ShowWindowAsync")))
        {
            orig = reinterpret_cast<void*>(&MockOrigShowWindowAsync);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "SetWindowPos")))
        {
            g_mock.detourSetWindowPos = detour;
            orig = reinterpret_cast<void*>(&MockOrigSetWindowPos);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "SetForegroundWindow")))
        {
            g_mock.detourSetForegroundWindow = detour;
            orig = reinterpret_cast<void*>(&MockOrigSetForegroundWindow);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "BringWindowToTop")))
        {
            orig = reinterpret_cast<void*>(&MockOrigBringWindowToTop);
        }
        else if (target == reinterpret_cast<void*>(GetProcAddress(u32, "SetActiveWindow")))
        {
            orig = reinterpret_cast<void*>(&MockOrigSetActiveWindow);
        }
        *original = orig;
        g_mock.hooks.push_back({target, detour, orig});
        return GAKU_OK;
    }

    GakuStatus MockHookRelease(void*, void* target)
    {
        std::lock_guard<std::mutex> lock(g_mock.hookMutex);
        for (auto it = g_mock.hooks.begin(); it != g_mock.hooks.end(); ++it)
        {
            if (it->target == target)
            {
                g_mock.hooks.erase(it);
                return GAKU_OK;
            }
        }
        return GAKU_E_UNAVAILABLE;
    }

    GakuStatus MockHookAcquireBatch(void* ctx, uint32_t count, const GakuHookRequest* reqs)
    {
        if (!reqs || count == 0 || count > 256) return GAKU_E_INVALID_ARGUMENT;
        for (uint32_t i = 0; i < count; ++i)
        {
            const GakuStatus st = MockHookAcquire(ctx, reqs[i].target, reqs[i].detour, reqs[i].original);
            if (st != GAKU_OK) return st;
        }
        return GAKU_OK;
    }

    GakuStatus MockQueryService(void*, const char* name, uint32_t version, uint32_t outSize, void* output)
    {
        if (!name || !output) return GAKU_E_INVALID_ARGUMENT;
        if (std::strcmp(name, GAKU_SERVICE_LOG) == 0 && version == GAKU_SERVICE_VERSION && outSize >= sizeof(GakuLogService))
        {
            auto* t = static_cast<GakuLogService*>(output);
            t->abiVersion = GAKU_SERVICE_VERSION;
            t->structSize = sizeof(*t);
            t->context = &g_mock;
            t->write = MockLogWrite;
            return GAKU_OK;
        }
        if (std::strcmp(name, GAKU_SERVICE_RUNTIME) == 0 && version == GAKU_SERVICE_VERSION && outSize >= sizeof(GakuRuntimeService))
        {
            auto* t = static_cast<GakuRuntimeService*>(output);
            t->abiVersion = GAKU_SERVICE_VERSION;
            t->structSize = sizeof(*t);
            t->gameRoot = L"C:\\mock";
            t->localRoot = L"C:\\mock\\local";
            t->pluginsRoot = L"C:\\mock\\plugins";
            t->getGameAssembly = MockGetGameAssembly;
            return GAKU_OK;
        }
        if (std::strcmp(name, GAKU_SERVICE_MAIN_THREAD) == 0 && version == GAKU_SERVICE_VERSION && outSize >= sizeof(GakuMainThreadService))
        {
            auto* t = static_cast<GakuMainThreadService*>(output);
            t->abiVersion = GAKU_SERVICE_VERSION;
            t->structSize = sizeof(*t);
            t->context = &g_mock;
            t->enqueue = MockMainThreadEnqueue;
            t->isMainThread = MockIsMainThread;
            return GAKU_OK;
        }
        if (std::strcmp(name, GAKU_SERVICE_HOOKS) == 0 && version == GAKU_SERVICE_VERSION && outSize >= sizeof(GakuHookService))
        {
            auto* t = static_cast<GakuHookService*>(output);
            t->abiVersion = GAKU_SERVICE_VERSION;
            t->structSize = sizeof(*t);
            t->context = &g_mock;
            t->acquire = MockHookAcquire;
            t->release = MockHookRelease;
            t->acquireBatch = MockHookAcquireBatch;
            return GAKU_OK;
        }
        if (std::strcmp(name, GAKU_SERVICE_DESKTOP_UI) == 0 && version == GAKU_SERVICE_VERSION && outSize >= sizeof(GakuDesktopUiService))
        {
            auto* t = static_cast<GakuDesktopUiService*>(output);
            t->abiVersion = GAKU_SERVICE_VERSION;
            t->structSize = sizeof(*t);
            t->bind = MockDesktopUiBind;
            return GAKU_OK;
        }
        if (std::strcmp(name, GAKU_SERVICE_LANGUAGE) == 0 && version == GAKU_LANGUAGE_VERSION && outSize >= sizeof(GakuLanguageServiceV1))
        {
            auto* t = static_cast<GakuLanguageServiceV1*>(output);
            t->abiVersion = GAKU_LANGUAGE_VERSION;
            t->structSize = sizeof(*t);
            t->getLanguage = MockGetLanguage;
            return GAKU_OK;
        }
        if (std::strcmp(name, GAKU_SERVICE_AUTOTOOLS_REGISTRY) == 0 &&
            version == GAKU_AUTOTOOLS_REGISTRY_VERSION &&
            outSize >= sizeof(GakuAutoToolsRegistryV1))
        {
            std::lock_guard<std::mutex> lock(g_mock.regMutex);
            if (!g_mock.hasRegistry) return GAKU_E_UNAVAILABLE;
            *static_cast<GakuAutoToolsRegistryV1*>(output) = g_mock.registry;
            return GAKU_OK;
        }
        return GAKU_E_UNAVAILABLE;
    }

    GakuStatus MockRegisterService(void*, const char* name, uint32_t tableSize, const void* table)
    {
        if (!name || !table) return GAKU_E_INVALID_ARGUMENT;
        if (std::strcmp(name, GAKU_SERVICE_AUTOTOOLS_REGISTRY) == 0)
        {
            if (tableSize < sizeof(GakuAutoToolsRegistryV1)) return GAKU_E_SIZE;
            std::lock_guard<std::mutex> lock(g_mock.regMutex);
            g_mock.registry = *static_cast<const GakuAutoToolsRegistryV1*>(table);
            g_mock.hasRegistry = true;
            return GAKU_OK;
        }
        return GAKU_E_UNAVAILABLE;
    }

    LRESULT CALLBACK UnityTestWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
            msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_KEYUP)
        {
            RecordedMsg rec{};
            rec.msg = msg;
            rec.wParam = wParam;
            rec.x = static_cast<int>(static_cast<short>(LOWORD(lParam)));
            rec.y = static_cast<int>(static_cast<short>(HIWORD(lParam)));

            if (g_mock.detourGetCursorPos)
            {
                auto fn = reinterpret_cast<BOOL(WINAPI*)(LPPOINT)>(g_mock.detourGetCursorPos);
                fn(&rec.spoofedCursor);
            }
            if (g_mock.detourGetKeyState)
            {
                auto fn = reinterpret_cast<SHORT(WINAPI*)(int)>(g_mock.detourGetKeyState);
                rec.keyState = fn(VK_LBUTTON);
            }
            if (g_mock.detourGetAsyncKeyState)
            {
                auto fn = reinterpret_cast<SHORT(WINAPI*)(int)>(g_mock.detourGetAsyncKeyState);
                rec.asyncKeyState = fn(VK_LBUTTON);
            }
            if (g_mock.detourGetForegroundWindow)
            {
                auto fn = reinterpret_cast<HWND(WINAPI*)()>(g_mock.detourGetForegroundWindow);
                rec.spoofedForeground = fn();
            }
            if (g_mock.detourWindowFromPoint)
            {
                auto fn = reinterpret_cast<HWND(WINAPI*)(POINT)>(g_mock.detourWindowFromPoint);
                rec.spoofedWindowAtPoint = fn(rec.spoofedCursor);
            }
            std::lock_guard<std::mutex> lock(g_mock.msgMutex);
            g_mock.messages.push_back(rec);
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    struct HttpClientResult
    {
        int statusCode{0};
        std::string headers;
        std::string body;
    };

    HttpClientResult HttpCall(uint16_t port, const std::string& method, const std::string& path,
                              const std::string& body = "", const std::string& token = "")
    {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        assert(s != INVALID_SOCKET);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        const int cr = connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
        assert(cr == 0);

        std::string req = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
        if (!token.empty()) req += "X-Gaku-Token: " + token + "\r\n";
        if (!body.empty()) req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
        req += "\r\n" + body;

        const int sr = send(s, req.data(), static_cast<int>(req.size()), 0);
        assert(sr == static_cast<int>(req.size()));

        std::string raw;
        char buf[4096];
        for (;;)
        {
            const int n = recv(s, buf, sizeof(buf), 0);
            if (n <= 0) break;
            raw.append(buf, static_cast<size_t>(n));
        }
        closesocket(s);

        const size_t split = raw.find("\r\n\r\n");
        assert(split != std::string::npos);
        HttpClientResult res;
        res.headers = raw.substr(0, split);
        res.body = raw.substr(split + 4);
        const size_t sp1 = res.headers.find(' ');
        assert(sp1 != std::string::npos);
        res.statusCode = std::atoi(res.headers.c_str() + sp1 + 1);
        return res;
    }

    // ---- Mock tool callbacks ----
    GakuStatus MockToolEcho(void*, const char* argsJson, uint32_t cap, char* out, uint32_t* req)
    {
        std::string resp = std::string(R"({"ok":true,"args":)") + (argsJson ? argsJson : "{}") + "}";
        const uint32_t needed = static_cast<uint32_t>(resp.size() + 1u);
        if (req) *req = needed;
        if (!out || cap < needed) return GAKU_E_SIZE;
        std::memcpy(out, resp.data(), resp.size() + 1u);
        return GAKU_OK;
    }

    GakuStatus MockToolLarge40KB(void*, const char*, uint32_t cap, char* out, uint32_t* req)
    {
        std::string big(40u * 1024u, 'A');
        std::string resp = R"({"ok":true,"blob":")" + big + R"("})";
        const uint32_t needed = static_cast<uint32_t>(resp.size() + 1u);
        if (req) *req = needed;
        if (!out || cap < needed) return GAKU_E_SIZE;
        std::memcpy(out, resp.data(), resp.size() + 1u);
        return GAKU_OK;
    }

    GakuStatus MockToolMainThreadCheck(void*, const char*, uint32_t cap, char* out, uint32_t* req)
    {
        const bool isMt = (MockIsMainThread(nullptr) != 0);
        std::string resp = isMt ? R"({"ok":true,"onMainThread":true})" : R"({"ok":false,"onMainThread":false})";
        const uint32_t needed = static_cast<uint32_t>(resp.size() + 1u);
        if (req) *req = needed;
        if (!out || cap < needed) return GAKU_E_SIZE;
        std::memcpy(out, resp.data(), resp.size() + 1u);
        return GAKU_OK;
    }

    GakuStatus MockToolMotionLoad(void*, const char* argsJson, uint32_t cap, char* out, uint32_t* req)
    {
        GakuMotion::jsonlite::Value v;
        std::string err;
        if (!GakuMotion::jsonlite::ParseText(argsJson ? argsJson : "{}", v, err))
            return GAKU_E_INVALID_ARGUMENT;
        g_mock.lastMotionLoaded = v.StringPath("motionKey", "");
        std::string resp = R"({"ok":true,"loaded":")" + g_mock.lastMotionLoaded + R"("})";
        const uint32_t needed = static_cast<uint32_t>(resp.size() + 1u);
        if (req) *req = needed;
        if (!out || cap < needed) return GAKU_E_SIZE;
        std::memcpy(out, resp.data(), resp.size() + 1u);
        return GAKU_OK;
    }

    GakuStatus MockCaptureBgr24Provider(void*,
                                        uint32_t reqW, uint32_t reqH,
                                        uint32_t* outW, uint32_t* outH,
                                        uint64_t* outUnityFrame,
                                        void* outPixels, size_t capacity,
                                        size_t* requiredBytes,
                                        char* errBuf, size_t errCapacity)
    {
        g_mock.providerCalls.fetch_add(1, std::memory_order_relaxed);
        g_mock.providerReqW.store(reqW, std::memory_order_relaxed);
        g_mock.providerReqH.store(reqH, std::memory_order_relaxed);

        const uint32_t w = reqW > 0 ? reqW : 4u;
        const uint32_t h = reqH > 0 ? reqH : 2u;
        const size_t needed = static_cast<size_t>(w) * static_cast<size_t>(h) * 3u;
        if (requiredBytes) *requiredBytes = needed;
        if (outW) *outW = w;
        if (outH) *outH = h;
        if (outUnityFrame) *outUnityFrame = 99u;

        if (!outPixels || capacity < needed)
        {
            if (errBuf && errCapacity > 0)
                std::snprintf(errBuf, errCapacity, "buffer too small");
            return GAKU_E_SIZE;
        }

        auto* dst = static_cast<uint8_t*>(outPixels);
        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                const size_t idx = (static_cast<size_t>(y) * w + x) * 3u;
                dst[idx + 0] = static_cast<uint8_t>(10 + x);
                dst[idx + 1] = static_cast<uint8_t>(20 + y);
                dst[idx + 2] = 30;
            }
        }
        return GAKU_OK;
    }

    void TestToolRegistryDirect()
    {
        GakuAutoTools::ToolRegistry reg;
        GakuMainThreadService mt{};
        MockQueryService(&g_mock, GAKU_SERVICE_MAIN_THREAD, GAKU_SERVICE_VERSION, sizeof(mt), &mt);
        reg.Initialize(&mt);
        const GakuAutoToolsRegistryV1 tbl = reg.BuildServiceTable();
        assert(tbl.abiVersion == GAKU_AUTOTOOLS_REGISTRY_VERSION);
        assert(tbl.structSize == sizeof(GakuAutoToolsRegistryV1));

        // Validation errors
        GakuAutoToolsToolDescV1 bad{};
        bad.abiVersion = 99u;
        bad.structSize = sizeof(bad);
        assert(tbl.registerTool(tbl.context, &bad) == GAKU_E_VERSION);

        bad.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        bad.structSize = 8u;
        assert(tbl.registerTool(tbl.context, &bad) == GAKU_E_SIZE);

        bad.structSize = sizeof(bad);
        assert(tbl.registerTool(tbl.context, &bad) == GAKU_E_INVALID_ARGUMENT);

        // Valid tool registration + conflict check
        GakuAutoToolsToolDescV1 d1{};
        d1.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        d1.structSize = sizeof(d1);
        d1.ownerPluginId = "pluginA";
        d1.name = "a.echo";
        d1.description = "Echo args";
        d1.inputSchemaJson = R"({"type":"object","properties":{"x":{"type":"integer"}}})";
        d1.executionThread = GAKU_AUTOTOOLS_THREAD_ANY;
        d1.invoke = &MockToolEcho;
        assert(tbl.registerTool(tbl.context, &d1) == GAKU_OK);

        GakuAutoToolsToolDescV1 conflict = d1;
        conflict.ownerPluginId = "pluginB";
        assert(tbl.registerTool(tbl.context, &conflict) == GAKU_E_CONFLICT);

        // Same owner update succeeds
        d1.description = "Echo updated";
        assert(tbl.registerTool(tbl.context, &d1) == GAKU_OK);

        // GAKU_E_SIZE retry (>16KB response)
        GakuAutoToolsToolDescV1 bigDesc{};
        bigDesc.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        bigDesc.structSize = sizeof(bigDesc);
        bigDesc.ownerPluginId = "pluginA";
        bigDesc.name = "a.big";
        bigDesc.description = "40KB payload";
        bigDesc.executionThread = GAKU_AUTOTOOLS_THREAD_ANY;
        bigDesc.invoke = &MockToolLarge40KB;
        assert(tbl.registerTool(tbl.context, &bigDesc) == GAKU_OK);

        int httpStatus = 0;
        std::string resp;
        assert(reg.InvokeTool("a.big", "{}", httpStatus, resp));
        assert(httpStatus == 200);
        assert(resp.size() > 40u * 1024u);

        // Frame provider registration + conflict + GAKU_E_SIZE retry + unregisterOwner
        GakuAutoToolsFrameProviderV1 fp{};
        fp.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        fp.structSize = sizeof(fp);
        fp.ownerPluginId = "screenshotmanager";
        fp.captureBgr24 = &MockCaptureBgr24Provider;
        assert(tbl.registerFrameProvider(tbl.context, &fp) == GAKU_OK);
        assert(reg.HasFrameProvider());

        GakuAutoToolsFrameProviderV1 fpConflict = fp;
        fpConflict.ownerPluginId = "other";
        assert(tbl.registerFrameProvider(tbl.context, &fpConflict) == GAKU_E_CONFLICT);

        std::vector<uint8_t> bgr;
        uint32_t fw = 0, fh = 0;
        uint64_t uf = 0;
        std::string owner, err;
        bool handled = false;
        assert(reg.TryCaptureFrameFromProvider(4, 2, bgr, fw, fh, uf, owner, handled, err));
        assert(handled && owner == "screenshotmanager" && fw == 4 && fh == 2 && uf == 99);
        assert(bgr.size() == 24u && bgr[0] == 10 && bgr[1] == 20 && bgr[2] == 30);

        assert(tbl.unregisterOwner(tbl.context, "pluginA") == GAKU_OK);
        assert(reg.ToolCount() == 0);
        assert(reg.HasFrameProvider()); // belongs to screenshotmanager
        assert(tbl.unregisterFrameProvider(tbl.context, "screenshotmanager") == GAKU_OK);
        assert(!reg.HasFrameProvider());

        std::printf("[PASS] ToolRegistry ABI, GAKU_E_SIZE retry, conflicts & owner cleanup\n");
    }

    void TestPresentCapturePixelsAndResize()
    {
        GakuAutoTools::PresentCapture pc;
        assert(!pc.IsHookInstalled());

        // 1. Unpack RGBA8 (4x2) -> BGR24
        const uint32_t w = 4, h = 2;
        std::vector<uint8_t> rgba(w * h * 4u);
        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                const size_t i = (static_cast<size_t>(y) * w + x) * 4u;
                rgba[i + 0] = 200; // R
                rgba[i + 1] = 100; // G
                rgba[i + 2] = 50;  // B
                rgba[i + 3] = 255; // A
            }
        }
        std::vector<uint8_t> bgr;
        assert(GakuAutoTools::PresentCapture::UnpackDxgiToBgr24(
            DXGI_FORMAT_R8G8B8A8_UNORM, w, h, rgba.data(), w * 4u, bgr));
        assert(bgr.size() == w * h * 3u);
        assert(bgr[0] == 50 && bgr[1] == 100 && bgr[2] == 200);

        // 2. Box downscale (4x2 -> 2x1) via ArmForTest + SimulatePresentForTest
        pc.ArmForTest(2, 1);
        assert(pc.SimulatePresentForTest(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, rgba.data(), w * 4u, 55u));
        std::vector<uint8_t> resized;
        uint32_t rw = 0, rh = 0;
        uint64_t uf = 0;
        std::string err;
        assert(pc.ConsumeTestResult(resized, rw, rh, uf, err));
        assert(rw == 2 && rh == 1 && uf == 55u && resized.size() == 6u);
        assert(resized[0] == 50 && resized[1] == 100 && resized[2] == 200);

        // 3. R10G10B10A2 unpack check
        std::vector<uint32_t> rgb10(2, (1023u << 0) | (511u << 10) | (0u << 20) | (3u << 30));
        assert(GakuAutoTools::PresentCapture::UnpackDxgiToBgr24(
            DXGI_FORMAT_R10G10B10A2_UNORM, 2, 1,
            reinterpret_cast<const uint8_t*>(rgb10.data()), 8u, bgr));
        assert(bgr[0] == 0 && bgr[1] >= 127 && bgr[1] <= 128 && bgr[2] == 255);

        std::printf("[PASS] PresentCapture pixel unpacking & resize\n");
    }

    void TestMainThreadTimeoutAndCancellation()
    {
        struct Queue
        {
            std::mutex m;
            std::deque<std::pair<GakuTaskFn, void*>> tasks;
        } q;

        GakuMainThreadService mt{};
        mt.abiVersion = GAKU_SERVICE_VERSION;
        mt.structSize = sizeof(mt);
        mt.context = &q;
        mt.enqueue = [](void* ctx, GakuTaskFn cb, void* userData) -> GakuStatus {
            auto* queue = static_cast<Queue*>(ctx);
            std::lock_guard<std::mutex> lock(queue->m);
            queue->tasks.emplace_back(cb, userData);
            return GAKU_OK;
        };
        mt.isMainThread = [](void*) -> uint32_t { return 0u; };

        std::atomic<bool> shuttingDown{false};

        // 1. Timeout before queued task starts -> CancelledBeforeRun, and later Drain() skips fn()
        auto ranFlag = std::make_shared<std::atomic<int>>(0);
        std::string err;
        GakuAutoTools::MainThreadRunStatus status = GakuAutoTools::MainThreadRunStatus::Completed;
        const bool ok1 = GakuAutoTools::RunOnMainThread(
            mt, shuttingDown, 40u,
            [ranFlag]() { ranFlag->fetch_add(1, std::memory_order_relaxed); },
            err, &status);
        assert(!ok1);
        assert(status == GakuAutoTools::MainThreadRunStatus::CancelledBeforeRun);
        assert(err.find("cancelled") != std::string::npos);

        // Drain the stale queued task: trampoline must observe Cancelled and skip callback.
        {
            std::pair<GakuTaskFn, void*> item{nullptr, nullptr};
            {
                std::lock_guard<std::mutex> lock(q.m);
                assert(q.tasks.size() == 1u);
                item = q.tasks.front();
                q.tasks.pop_front();
            }
            item.first(item.second);
        }
        assert(ranFlag->load(std::memory_order_acquire) == 0);

        // 2. Task starts Running on main thread, caller times out cleanly without UAF on shared result
        auto sharedOut = std::make_shared<std::atomic<int>>(0);
        auto started = std::make_shared<std::atomic<bool>>(false);
        std::thread fakeMain([&]() {
            for (int i = 0; i < 100; ++i)
            {
                std::pair<GakuTaskFn, void*> item{nullptr, nullptr};
                {
                    std::lock_guard<std::mutex> lock(q.m);
                    if (!q.tasks.empty())
                    {
                        item = q.tasks.front();
                        q.tasks.pop_front();
                    }
                }
                if (item.first)
                {
                    item.first(item.second);
                    return;
                }
                Sleep(2);
            }
        });

        std::string err2;
        GakuAutoTools::MainThreadRunStatus status2 = GakuAutoTools::MainThreadRunStatus::Completed;
        const bool ok2 = GakuAutoTools::RunOnMainThread(
            mt, shuttingDown, 35u,
            [started, sharedOut]() {
                started->store(true, std::memory_order_release);
                Sleep(100);
                sharedOut->store(42, std::memory_order_release);
            },
            err2, &status2);
        assert(!ok2);
        assert(started->load(std::memory_order_acquire));
        assert(status2 == GakuAutoTools::MainThreadRunStatus::TimedOutWhileRunning);
        fakeMain.join();
        assert(sharedOut->load(std::memory_order_acquire) == 42);

        std::printf("[PASS] MainThread timeout cancellation & safe late completion\n");
    }

    void TestWindowGuardCrossThreadNoDeadlock()
    {
        std::mutex callbacksMutex;
        std::atomic<bool> stop{false};
        std::atomic<bool> ready{false};
        std::atomic<bool> holdGate{false};
        std::atomic<bool> waiterParked{false};
        HWND unityHwnd = nullptr;

        std::thread fakeUnity([&]() {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"GakuAutoToolsTestUnityDeadlock";
            RegisterClassExW(&wc);

            unityHwnd = CreateWindowExW(
                WS_EX_TOOLWINDOW,
                wc.lpszClassName,
                L"TestUnityDeadlock",
                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                10, 10, 200, 200,
                nullptr, nullptr, wc.hInstance, nullptr);
            ready.store(true, std::memory_order_release);

            while (!stop.load(std::memory_order_acquire))
            {
                if (holdGate.load(std::memory_order_acquire))
                {
                    waiterParked.store(true, std::memory_order_release);
                    std::lock_guard<std::mutex> lock(callbacksMutex);
                }
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                Sleep(2);
            }
            if (unityHwnd) DestroyWindow(unityHwnd);
        });

        while (!ready.load(std::memory_order_acquire))
            Sleep(1);
        assert(unityHwnd != nullptr);

        GakuAutoTools::WindowGuard wg;
        wg.SetTestWindows(unityHwnd, nullptr, nullptr);
        std::string err;
        assert(wg.Initialize(nullptr, false, err));

        // Simulate DesktopUI holding g_callbacks while Unity main thread blocks waiting for g_callbacks
        {
            std::lock_guard<std::mutex> lock(callbacksMutex);
            holdGate.store(true, std::memory_order_release);
            while (!waiterParked.load(std::memory_order_acquire))
                Sleep(1);
            Sleep(10); // Ensure fakeUnity is blocked on callbacksMutex

            wg.SetKeepBottomAsync(true);
            wg.RequestSendAllToBottomAsync(true);
            wg.RequestTaskbarRefreshAsync();
            wg.SendAllToBottom(true);

            holdGate.store(false, std::memory_order_release);
        }
        assert(wg.RequestTaskbarRefreshNow());

        wg.Shutdown();
        stop.store(true, std::memory_order_release);
        fakeUnity.join();
        std::printf("[PASS] WindowGuard cross-thread async & SWP_ASYNCWINDOWPOS deadlock regression\n");
    }

    void TestDesktopUiPanelStringsAndFormatting()
    {
        const auto& en = GakuAutoTools::GetDesktopUiStrings(GAKU_LANGUAGE_ENGLISH);
        assert(std::strcmp(en.httpServerLabel, "HTTP server") == 0);
        assert(std::strcmp(en.online, "Online") == 0);
        assert(std::strcmp(en.offline, "Offline") == 0);
        assert(std::strcmp(en.agentStateLabel, "Agent state") == 0);
        assert(std::strcmp(en.activePrefix, "Active") == 0);
        assert(std::strcmp(en.idlePrefix, "Idle") == 0);
        assert(std::strcmp(en.recentTitle, "Recent requests") == 0);
        assert(std::strcmp(en.chkInputGuard, "Input guard###InputGuard") == 0);
        assert(std::strcmp(en.chkKeepBottom, "Keep bottom###KeepBottom") == 0);
        assert(std::strcmp(en.chkMuteAudio, "Mute audio###MuteAudio") == 0);

        const auto& zhHans = GakuAutoTools::GetDesktopUiStrings(GAKU_LANGUAGE_SIMPLIFIED_CHINESE);
        assert(std::strcmp(zhHans.chkInputGuard, "输入保护###InputGuard") == 0);
        assert(std::strcmp(zhHans.chkKeepBottom, "保持置底###KeepBottom") == 0);
        assert(std::strcmp(zhHans.chkMuteAudio, "静音音频###MuteAudio") == 0);

        for (uint32_t lang : {GAKU_LANGUAGE_ENGLISH, GAKU_LANGUAGE_SIMPLIFIED_CHINESE,
                              GAKU_LANGUAGE_TRADITIONAL_CHINESE, GAKU_LANGUAGE_JAPANESE})
        {
            const auto& s = GakuAutoTools::GetDesktopUiStrings(lang);
            assert(s.tipInputGuard && s.tipInputGuard[0] != '\0');
            assert(s.tipKeepBottom && s.tipKeepBottom[0] != '\0');
            assert(s.tipMuteAudio && s.tipMuteAudio[0] != '\0');
        }

        GakuAutoTools::AgentTelemetrySnapshot snap{};
        const std::string idle = GakuAutoTools::FormatActivitySummary(snap, 1000ULL, en);
        assert(idle.find("Idle") == 0);
        snap.inFlight = 1;
        const std::string active = GakuAutoTools::FormatActivitySummary(snap, 1000ULL, en);
        assert(active.find("Active") == 0);
        std::printf("[PASS] DesktopUiPanel 4-language strings, tooltips & Sentence case\n");
    }

    void WriteJsonStringField(GakuAutoTools::Json::Builder& j, const char* key, const std::string& val)
    {
        j.KvString(key, val);
    }

    void ExportVectorEntry(GakuAutoTools::Json::Builder& j,
                           const char* id,
                           const char* capability,
                           const char* polarity,
                           const char* producer,
                           const char* method,
                           const char* path,
                           const std::string& requestBody,
                           int httpStatus,
                           const std::string& rawBody,
                           const std::string& headers = "")
    {
        j.BeginObject();
        j.KvString("id", id);
        j.KvString("capability", capability);
        j.KvString("polarity", polarity);
        j.KvString("producer", producer);
        j.KvString("method", method);
        j.KvString("path", path);
        j.KvString("requestBody", requestBody);
        j.KvInt("httpStatus", httpStatus);
        if (!headers.empty())
            j.KvString("headers", headers);
        j.KvString("rawBody", rawBody);
        j.EndObject();
    }

    std::string RunVectorExportsAndPerf(uint16_t testPort, const std::string& token, int perfRuns)
    {
        using Clock = std::chrono::steady_clock;

        GakuAutoTools::Json::Builder j;
        j.BeginObject();
        j.KvString("schema", "gaku.autotools.protocol_vectors.raw.v1");
        j.KvString("pluginVersion", GakuAutoTools::kPluginVersion);

        j.Key("samples");
        j.BeginArray();

        // Core endpoints
        {
            auto rStatus = HttpCall(testPort, "GET", "/status", "", token);
            ExportVectorEntry(j, "status.ok", "core", "positive", "http_dll",
                              "GET", "/status", "", rStatus.statusCode, rStatus.body);

            auto rHealth = HttpCall(testPort, "GET", "/health", "", token);
            ExportVectorEntry(j, "health.ok", "core", "positive", "http_dll",
                              "GET", "/health", "", rHealth.statusCode, rHealth.body);

            auto rTools = HttpCall(testPort, "GET", "/tools", "", token);
            ExportVectorEntry(j, "tools.ok", "core", "positive", "http_dll",
                              "GET", "/tools", "", rTools.statusCode, rTools.body);

            auto rUnauth = HttpCall(testPort, "GET", "/status");
            ExportVectorEntry(j, "status.unauth", "virtual_input_ready_signal", "rejection", "http_dll",
                              "GET", "/status", "", rUnauth.statusCode, rUnauth.body);

            // Positive virtual_input_ready_signal sample is /status with windowFound=true, virtualInputHooks=true
            ExportVectorEntry(j, "virtual_input_ready_signal.ok", "virtual_input_ready_signal", "positive", "http_dll",
                              "GET", "/status", "", rStatus.statusCode, rStatus.body);
        }

        // present_capture: positive (mock frame provider registered) & rejection (no provider -> 503)
        {
            GakuAutoToolsFrameProviderV1 fp{};
            fp.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
            fp.structSize = sizeof(fp);
            fp.ownerPluginId = "screenshotmanager";
            fp.captureBgr24 = &MockCaptureBgr24Provider;
            g_mock.registry.registerFrameProvider(g_mock.registry.context, &fp);

            auto rFrameOk = HttpCall(testPort, "GET", "/frame.raw?width=4&height=2", "", token);
            const std::string frameSummary =
                std::string(R"({"byteLength":)") + std::to_string(rFrameOk.body.size()) + "}";
            ExportVectorEntry(j, "present_capture.ok", "present_capture", "positive", "http_dll",
                              "GET", "/frame.raw?width=4&height=2", "", rFrameOk.statusCode, frameSummary, rFrameOk.headers);

            g_mock.registry.unregisterFrameProvider(g_mock.registry.context, "screenshotmanager");
            auto rFrameErr = HttpCall(testPort, "GET", "/frame.raw?width=4&height=2", "", token);
            ExportVectorEntry(j, "present_capture.unavailable", "present_capture", "rejection", "http_dll",
                              "GET", "/frame.raw?width=4&height=2", "", rFrameErr.statusCode, rFrameErr.body);
        }

        // virtual_input: positive (base.tap) & rejection (invalid types)
        {
            const std::string tapOkReq = R"({"name":"base.tap","arguments":{"x":123,"y":245,"holdMs":20}})";
            auto rTapOk = HttpCall(testPort, "POST", "/call", tapOkReq, token);
            ExportVectorEntry(j, "virtual_input.ok", "virtual_input", "positive", "http_dll",
                              "POST", "/call", tapOkReq, rTapOk.statusCode, rTapOk.body);

            const std::string tapBadReq = R"({"x":"bad","y":245})";
            auto rTapBad = HttpCall(testPort, "POST", "/input/tap", tapBadReq, token);
            ExportVectorEntry(j, "virtual_input.invalid_args", "virtual_input", "rejection", "http_dll",
                              "POST", "/input/tap", tapBadReq, rTapBad.statusCode, rTapBad.body);
        }

        // input_text: positive & rejection
        {
            const std::string textOkReq = R"({"text":"Ab1"})";
            auto rTextOk = HttpCall(testPort, "POST", "/input/text", textOkReq, token);
            ExportVectorEntry(j, "input_text.ok", "input_text", "positive", "http_dll",
                              "POST", "/input/text", textOkReq, rTextOk.statusCode, rTextOk.body);

            const std::string textBadReq = R"({"text":""})";
            auto rTextBad = HttpCall(testPort, "POST", "/input/text", textBadReq, token);
            ExportVectorEntry(j, "input_text.empty", "input_text", "rejection", "http_dll",
                              "POST", "/input/text", textBadReq, rTextBad.statusCode, rTextBad.body);
        }

        // input_backspace: positive & rejection
        {
            const std::string bsOkReq = R"({"count":2})";
            auto rBsOk = HttpCall(testPort, "POST", "/input/backspace", bsOkReq, token);
            ExportVectorEntry(j, "input_backspace.ok", "input_backspace", "positive", "http_dll",
                              "POST", "/input/backspace", bsOkReq, rBsOk.statusCode, rBsOk.body);

            const std::string bsBadReq = R"({"count":-1})";
            auto rBsBad = HttpCall(testPort, "POST", "/input/backspace", bsBadReq, token);
            ExportVectorEntry(j, "input_backspace.negative", "input_backspace", "rejection", "http_dll",
                              "POST", "/input/backspace", bsBadReq, rBsBad.statusCode, rBsBad.body);
        }

        // bound_graceful_exit: positive (dryRun) & rejections (pid mismatch, startTime mismatch)
        {
            const std::string exitOkReq = R"({"installDir":"C:\\mock","dryRun":true})";
            auto rExitOk = HttpCall(testPort, "POST", "/lifecycle/exit", exitOkReq, token);
            ExportVectorEntry(j, "bound_graceful_exit.ok", "bound_graceful_exit", "positive", "http_dll",
                              "POST", "/lifecycle/exit", exitOkReq, rExitOk.statusCode, rExitOk.body);

            const std::string exitBadPidReq = R"({"pid":99999999})";
            auto rExitBadPid = HttpCall(testPort, "POST", "/lifecycle/exit", exitBadPidReq, token);
            ExportVectorEntry(j, "bound_graceful_exit.pid_mismatch", "bound_graceful_exit", "rejection", "http_dll",
                              "POST", "/lifecycle/exit", exitBadPidReq, rExitBadPid.statusCode, rExitBadPid.body);

            const std::string exitBadStartReq = R"({"startTime":"1"})";
            auto rExitBadStart = HttpCall(testPort, "POST", "/lifecycle/exit", exitBadStartReq, token);
            ExportVectorEntry(j, "bound_graceful_exit.start_time_mismatch", "bound_graceful_exit", "rejection", "http_dll",
                              "POST", "/lifecycle/exit", exitBadStartReq, rExitBadStart.statusCode, rExitBadStart.body);
        }

        // unity_ui_snapshot & ui_snapshot_seq: positive via real UiSnapshot::ToJson, rejection via real HTTP /ui/snapshot (no IL2CPP)
        {
            GakuAutoTools::UiSnapshot snapPos;
            snapPos.runtimeReady = true;
            snapPos.snapshotSeq = 8;
            snapPos.ticks = 42;
            snapPos.activeScene = "ExamScene";
            snapPos.topScreen = "ExamScreenPresenter";
            snapPos.screenWidth = 720;
            snapPos.screenHeight = 1280;
            snapPos.clientWidth = 540;
            snapPos.clientHeight = 960;
            snapPos.nodesVisited = 12;
            snapPos.truncated = false;
            GakuAutoTools::UiTextEntry te{};
            te.kind = "tmp_text";
            te.text = "TURN 9";
            te.name = "TurnText";
            te.path = "Canvas/TurnText";
            te.rect = {10, 20, 100, 30, 60, 35, true};
            snapPos.texts.push_back(te);
            GakuAutoTools::UiButtonEntry be{};
            be.kind = "button";
            be.name = "EndTurnBtn";
            be.path = "Canvas/EndTurnBtn";
            be.label = "OK";
            be.interactable = true;
            be.rect = {200, 900, 140, 60, 270, 930, true};
            snapPos.buttons.push_back(be);
            const std::string snapPosJson = snapPos.ToJson(true);

            ExportVectorEntry(j, "unity_ui_snapshot.ok", "unity_ui_snapshot", "positive", "ui_snapshot_to_json",
                              "LOCAL", "UiSnapshot::ToJson(true)", "", 200, snapPosJson);
            ExportVectorEntry(j, "ui_snapshot_seq.ok", "ui_snapshot_seq", "positive", "ui_snapshot_to_json",
                              "LOCAL", "UiSnapshot::ToJson(true)", "", 200, snapPosJson);

            auto rSnapHttp = HttpCall(testPort, "GET", "/ui/snapshot", "", token);
            ExportVectorEntry(j, "unity_ui_snapshot.runtime_not_ready", "unity_ui_snapshot", "rejection", "http_dll",
                              "GET", "/ui/snapshot", "", rSnapHttp.statusCode, rSnapHttp.body);
            ExportVectorEntry(j, "ui_snapshot_seq.runtime_not_ready", "ui_snapshot_seq", "rejection", "http_dll",
                              "GET", "/ui/snapshot", "", rSnapHttp.statusCode, rSnapHttp.body);
        }

        // r2_exam_direct: positive (runtime_model with score=0), rejection (unavailable), plus real /exam/probe
        {
            GakuAutoTools::UiSnapshot snapExamOk;
            snapExamOk.runtimeReady = true;
            snapExamOk.snapshotSeq = 8;
            snapExamOk.ticks = 42;
            snapExamOk.topScreen = "ExamScreenPresenter";
            snapExamOk.examState.present = true;
            snapExamOk.examState.available = true;
            snapExamOk.examState.sourceKind = "runtime_model";
            snapExamOk.examState.examInstanceId = "exam-0x1234";
            snapExamOk.examState.stateSeq = 3;
            snapExamOk.examState.remainingTurns = 9;
            snapExamOk.examState.hp = 17;
            snapExamOk.examState.score = 0;
            snapExamOk.examState.stable = true;
            snapExamOk.examState.occluded = false;
            snapExamOk.examState.modalOpen = false;
            snapExamOk.examState.actionReflected = true;
            ExportVectorEntry(j, "r2_exam_direct.ok", "r2_exam_direct", "positive", "ui_snapshot_to_json",
                              "LOCAL", "UiSnapshot::ToJson(false)", "", 200, snapExamOk.ToJson(false));

            GakuAutoTools::UiSnapshot snapExamUnavail;
            snapExamUnavail.runtimeReady = true;
            snapExamUnavail.snapshotSeq = 7;
            snapExamUnavail.topScreen = "ExamScreenPresenter";
            snapExamUnavail.examState.present = true;
            snapExamUnavail.examState.available = false;
            snapExamUnavail.examState.sourceKind = "unavailable";
            snapExamUnavail.examState.reason = "runtime_model_not_resolved";
            ExportVectorEntry(j, "r2_exam_direct.unavailable", "r2_exam_direct", "rejection", "ui_snapshot_to_json",
                              "LOCAL", "UiSnapshot::ToJson(false)", "", 200, snapExamUnavail.ToJson(false));

            auto rExamProbe = HttpCall(testPort, "GET", "/exam/probe?depth=2", "", token);
            ExportVectorEntry(j, "r2_exam_direct.probe_no_runtime", "r2_exam_direct", "rejection", "http_dll",
                              "GET", "/exam/probe?depth=2", "", rExamProbe.statusCode, rExamProbe.body);
        }

        j.EndArray();

        // Perf measurements: warmup 5 + perfRuns timed iterations
        const int warmup = 5;
        const int runs = perfRuns > 0 ? perfRuns : 20;

        GakuAutoTools::UiSnapshot perfSnap;
        perfSnap.runtimeReady = true;
        perfSnap.snapshotSeq = 8;
        perfSnap.ticks = 42;
        perfSnap.topScreen = "ExamScreenPresenter";
        perfSnap.examState.present = true;
        perfSnap.examState.available = true;
        perfSnap.examState.sourceKind = "runtime_model";
        perfSnap.examState.examInstanceId = "exam-0x1234";
        perfSnap.examState.stateSeq = 3;
        perfSnap.examState.remainingTurns = 9;
        perfSnap.examState.hp = 17;
        perfSnap.examState.score = 0;
        perfSnap.examState.stable = true;

        for (int i = 0; i < warmup; ++i)
        {
            volatile size_t n = perfSnap.ToJson(false).size();
            (void)n;
        }
        std::vector<double> snapUs;
        snapUs.reserve(static_cast<size_t>(runs));
        for (int i = 0; i < runs; ++i)
        {
            const auto t0 = Clock::now();
            std::string s = perfSnap.ToJson(false);
            const auto t1 = Clock::now();
            (void)s;
            snapUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }

        for (int i = 0; i < warmup; ++i)
        {
            auto r = HttpCall(testPort, "GET", "/status", "", token);
            (void)r;
        }
        std::vector<double> statusHttpUs;
        statusHttpUs.reserve(static_cast<size_t>(runs));
        for (int i = 0; i < runs; ++i)
        {
            const auto t0 = Clock::now();
            auto r = HttpCall(testPort, "GET", "/status", "", token);
            const auto t1 = Clock::now();
            (void)r;
            statusHttpUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }

        j.Key("perf");
        j.BeginObject();
        j.KvInt("warmupRuns", warmup);
        j.KvInt("measuredRuns", runs);
        j.Key("uiSnapshotToJsonUs");
        j.BeginArray();
        for (double v : snapUs) j.Int(static_cast<int64_t>(v + 0.5));
        j.EndArray();
        j.Key("statusHttpLoopbackUs");
        j.BeginArray();
        for (double v : statusHttpUs) j.Int(static_cast<int64_t>(v + 0.5));
        j.EndArray();
        j.EndObject();

        j.EndObject();
        return j.Take();
    }
}

int main(int argc, char** argv)
{
    std::string exportPath;
    int perfRuns = 20;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--export-vectors") == 0 && i + 1 < argc)
        {
            exportPath = argv[++i];
        }
        else if (std::strcmp(argv[i], "--perf-runs") == 0 && i + 1 < argc)
        {
            perfRuns = std::atoi(argv[++i]);
        }
    }
    WSADATA wsa{};
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);

    TestToolRegistryDirect();
    TestPresentCapturePixelsAndResize();
    TestMainThreadTimeoutAndCancellation();
    TestWindowGuardCrossThreadNoDeadlock();
    TestDesktopUiPanelStringsAndFormatting();

    const uint16_t testPort = 17199;
    SetEnvironmentVariableW(L"GAKU_AUTOTOOLS_PORT", L"17199");
    SetEnvironmentVariableW(L"GAKU_AUTOTOOLS_TOKEN", L"secret-test-token");

    const std::wstring dllPath = L"build\\native\\GakuAutoTools.dll";
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    if (!mod) mod = LoadLibraryW(L"GakuAutoTools.dll");
    assert(mod != nullptr);

    auto queryFn = reinterpret_cast<FnGakuPlugin_Query>(GetProcAddress(mod, "GakuPlugin_Query"));
    assert(queryFn != nullptr);

    // ABI negotiation error path checks
    GakuPluginDescriptor desc{};
    assert(queryFn(999u, sizeof(desc), &desc) == GAKU_E_VERSION);
    assert(queryFn(GAKU_ABI_VERSION, sizeof(desc), nullptr) == GAKU_E_INVALID_ARGUMENT);
    assert(queryFn(GAKU_ABI_VERSION, 8u, &desc) == GAKU_E_SIZE);
    assert(queryFn(GAKU_ABI_VERSION, sizeof(desc), &desc) == GAKU_OK);
    assert(std::strcmp(desc.id, "gaku.autotools") == 0);
    assert(desc.version && std::strcmp(desc.version, "0.2.0") == 0);
    assert(desc.activate != nullptr && desc.onTick != nullptr && desc.shutdown != nullptr);
    std::printf("[PASS] GakuPlugin_Query ABI v1 validation\n");

    auto queryMetaFn = reinterpret_cast<FnGakuPlugin_QueryMetadata>(
        GetProcAddress(mod, "GakuPlugin_QueryMetadata"));
    assert(queryMetaFn != nullptr);

    GakuPluginMetadataV1 meta{};
    assert(queryMetaFn(999u, sizeof(meta), &meta) == GAKU_E_VERSION);
    assert(queryMetaFn(GAKU_METADATA_ABI_VERSION, sizeof(meta), nullptr) == GAKU_E_INVALID_ARGUMENT);
    assert(queryMetaFn(GAKU_METADATA_ABI_VERSION, 8u, &meta) == GAKU_E_SIZE);
    assert(queryMetaFn(GAKU_METADATA_ABI_VERSION, GAKU_METADATA_V1_BASE_SIZE - 1u, &meta) == GAKU_E_SIZE);
    assert(queryMetaFn(GAKU_METADATA_ABI_VERSION, GAKU_METADATA_V1_BASE_SIZE, &meta) == GAKU_OK);
    assert(meta.structSize == GAKU_METADATA_V1_BASE_SIZE);
    meta = {};
    assert(queryMetaFn(GAKU_METADATA_ABI_VERSION, sizeof(meta), &meta) == GAKU_OK);
    assert(meta.abiVersion == GAKU_METADATA_ABI_VERSION);
    assert(meta.structSize == sizeof(GakuPluginMetadataV1));
    assert(meta.originalAuthor && std::strcmp(meta.originalAuthor, "crested-ezios") == 0);
    assert(meta.maintainerCount == 0 && meta.maintainers == nullptr);
    assert(meta.repositoryUrl && std::strcmp(meta.repositoryUrl, "https://github.com/crested-ezios/GakuAutoTools") == 0);
    assert(meta.releaseUrl && std::strcmp(meta.releaseUrl, "https://github.com/crested-ezios/GakuAutoTools/releases") == 0);
    assert(meta.issuesUrl && std::strcmp(meta.issuesUrl, "https://github.com/crested-ezios/GakuAutoTools/issues") == 0);
    assert(meta.localizedSummaryCount == 4 && meta.localizedSummaries != nullptr);
    assert(meta.dependencyCount == 0 && meta.dependencies == nullptr);
    std::printf("[PASS] GakuPlugin_QueryMetadata ABI v1 (decoupled, 0 dependencies)\n");

    // Start synthetic Unity window + main-thread message loop
    std::atomic<bool> windowReady{false};
    std::atomic<bool> stopWindow{false};
    std::thread unityThread([&]() {
        g_mock.unityThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = UnityTestWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"UnityWndClass";
        RegisterClassExW(&wc);

        HWND hwnd = CreateWindowExW(0, L"UnityWndClass", L"gakumas", WS_OVERLAPPEDWINDOW,
            100, 120, 560, 1000, nullptr, nullptr, wc.hInstance, nullptr);
        assert(hwnd != nullptr);
        g_mock.unityHwnd.store(hwnd, std::memory_order_release);
        windowReady.store(true, std::memory_order_release);

        MSG msg{};
        while (!stopWindow.load(std::memory_order_acquire))
        {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (desc.onTick)
            {
                for (;;)
                {
                    std::pair<GakuTaskFn, void*> task{nullptr, nullptr};
                    {
                        std::lock_guard<std::mutex> lock(g_mock.mtMutex);
                        if (g_mock.mainThreadQueue.empty()) break;
                        task = g_mock.mainThreadQueue.front();
                        g_mock.mainThreadQueue.pop_front();
                    }
                    task.first(task.second);
                }
            }
            Sleep(5);
        }
        DestroyWindow(hwnd);
        UnregisterClassW(L"UnityWndClass", wc.hInstance);
    });

    while (!windowReady.load(std::memory_order_acquire)) Sleep(5);

    void* pluginState = nullptr;
    GakuHostApi hostApi{GAKU_ABI_VERSION, sizeof(GakuHostApi), &g_mock, MockQueryService, MockRegisterService};
    assert(desc.activate(&hostApi, &pluginState) == GAKU_OK);
    assert(pluginState != nullptr);
    assert(g_mock.hasRegistry);

    // Ensure onTick runs on Unity thread via queued task
    {
        struct TickBridge { void (*onTick)(void*, float); void* state; std::atomic<bool> done{false}; } tb{desc.onTick, pluginState};
        MockMainThreadEnqueue(&g_mock, [](void* p) {
            auto* b = static_cast<TickBridge*>(p);
            b->onTick(b->state, 0.016f);
            b->done.store(true, std::memory_order_release);
        }, &tb);
        while (!tb.done.load(std::memory_order_acquire)) Sleep(5);
    }

    if (desc.onRuntimeReady) desc.onRuntimeReady(pluginState);

    // IMPORTANT: Neither Activate() nor OnRuntimeReady() may acquire Present hook eagerly!
    {
        std::lock_guard<std::mutex> lock(g_mock.hookMutex);
        assert(g_mock.hooks.size() == 12); // 6 VirtualInput + 6 WindowGuard (zero Present hook)
    }

    // 1. Auth guard check
    auto unauth = HttpCall(testPort, "GET", "/health");
    assert(unauth.statusCode == 401);

    // 2. /health and /status
    auto health = HttpCall(testPort, "GET", "/health", "", "secret-test-token");
    assert(health.statusCode == 200);
    assert(health.body.find("\"windowFound\":true") != std::string::npos);
    assert(health.body.find("\"virtualInputHooks\":true") != std::string::npos);

    auto status = HttpCall(testPort, "GET", "/status", "", "secret-test-token");
    assert(status.statusCode == 200);
    assert(status.body.find("\"toolCount\":12") != std::string::npos);
    assert(status.body.find("\"textInputReady\":true") != std::string::npos);
    assert(status.body.find("\"virtualInputReady\":true") != std::string::npos);
    assert(status.body.find("\"pid\":") != std::string::npos);
    assert(status.body.find("\"processStartTime\":") != std::string::npos);
    assert(status.body.find("\"hookInstalled\":false") != std::string::npos);
    std::printf("[PASS] HTTP /health, /status, auth & zero eager Present hook\n");

    // 3. GET /tools lists all 12 base.* tools
    auto tools0 = HttpCall(testPort, "GET", "/tools", "", "secret-test-token");
    assert(tools0.statusCode == 200);
    assert(tools0.body.find("\"base.status\"") != std::string::npos);
    assert(tools0.body.find("\"base.ui_snapshot\"") != std::string::npos);
    assert(tools0.body.find("\"base.tap\"") != std::string::npos);
    assert(tools0.body.find("\"base.swipe\"") != std::string::npos);
    assert(tools0.body.find("\"base.set_input_guard\"") != std::string::npos);
    assert(tools0.body.find("\"base.fit_window\"") != std::string::npos);
    assert(tools0.body.find("\"base.resize_window\"") != std::string::npos);
    assert(tools0.body.find("\"base.input_text\"") != std::string::npos);
    assert(tools0.body.find("\"base.input_backspace\"") != std::string::npos);
    assert(tools0.body.find("\"base.graceful_exit\"") != std::string::npos);
    assert(tools0.body.find("\"executionThread\":\"main\"") != std::string::npos);

    // 4. Register dynamic plugin tools + test POST /call (main-thread + >16KB retry + base.tap)
    {
        GakuAutoToolsToolDescV1 mLoad{};
        mLoad.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        mLoad.structSize = sizeof(mLoad);
        mLoad.ownerPluginId = "gakumotion";
        mLoad.name = "motion.load";
        mLoad.description = "Load motion track";
        mLoad.inputSchemaJson = R"({"type":"object","properties":{"motionKey":{"type":"string"}},"required":["motionKey"]})";
        mLoad.executionThread = GAKU_AUTOTOOLS_THREAD_ANY;
        mLoad.invoke = &MockToolMotionLoad;
        assert(g_mock.registry.registerTool(g_mock.registry.context, &mLoad) == GAKU_OK);

        GakuAutoToolsToolDescV1 mtTool{};
        mtTool.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        mtTool.structSize = sizeof(mtTool);
        mtTool.ownerPluginId = "gakumotion";
        mtTool.name = "motion.main_check";
        mtTool.description = "Verify Unity main thread execution";
        mtTool.executionThread = GAKU_AUTOTOOLS_THREAD_MAIN;
        mtTool.invoke = &MockToolMainThreadCheck;
        assert(g_mock.registry.registerTool(g_mock.registry.context, &mtTool) == GAKU_OK);

        GakuAutoToolsToolDescV1 bigTool{};
        bigTool.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        bigTool.structSize = sizeof(bigTool);
        bigTool.ownerPluginId = "gakumotion";
        bigTool.name = "motion.big_payload";
        bigTool.description = "40KB JSON response";
        bigTool.executionThread = GAKU_AUTOTOOLS_THREAD_ANY;
        bigTool.invoke = &MockToolLarge40KB;
        assert(g_mock.registry.registerTool(g_mock.registry.context, &bigTool) == GAKU_OK);
    }

    auto tools1 = HttpCall(testPort, "GET", "/tools", "", "secret-test-token");
    assert(tools1.statusCode == 200);
    assert(tools1.body.find("\"motion.load\"") != std::string::npos);
    assert(tools1.body.find("\"motion.main_check\"") != std::string::npos);

    auto callLoad = HttpCall(testPort, "POST", "/call",
        R"({"name":"motion.load","arguments":{"motionKey":"test/wave.vmd"}})", "secret-test-token");
    assert(callLoad.statusCode == 200);
    assert(callLoad.body.find("\"test/wave.vmd\"") != std::string::npos);
    assert(g_mock.lastMotionLoaded == "test/wave.vmd");

    auto callMt = HttpCall(testPort, "POST", "/call",
        R"({"name":"motion.main_check","arguments":{}})", "secret-test-token");
    assert(callMt.statusCode == 200);
    assert(callMt.body.find("\"onMainThread\":true") != std::string::npos);

    auto callBig = HttpCall(testPort, "POST", "/call",
        R"({"name":"motion.big_payload"})", "secret-test-token");
    assert(callBig.statusCode == 200);
    assert(callBig.body.size() > 40u * 1024u);

    auto callUnknown = HttpCall(testPort, "POST", "/call",
        R"({"name":"no.such.tool"})", "secret-test-token");
    assert(callUnknown.statusCode == 404);

    // Removed legacy business endpoints MUST return 404
    assert(HttpCall(testPort, "GET", "/motion/list", "", "secret-test-token").statusCode == 404);
    assert(HttpCall(testPort, "POST", "/motion/command", "{}", "secret-test-token").statusCode == 404);
    assert(HttpCall(testPort, "GET", "/scene/nodes", "", "secret-test-token").statusCode == 404);
    assert(HttpCall(testPort, "GET", "/diag/physics", "", "secret-test-token").statusCode == 404);
    assert(HttpCall(testPort, "GET", "/diag/face", "", "secret-test-token").statusCode == 404);
    assert(HttpCall(testPort, "POST", "/screenshot/3d", "{}", "secret-test-token").statusCode == 404);
    std::printf("[PASS] GET /tools, POST /call (main-thread + >16KB retry), and legacy endpoint removal\n");

    // 5. Thread isolation + VirtualInput tap via POST /call("base.tap") + swipe via /input/swipe
    std::atomic<bool> tapDone{false};
    std::thread nonUnityReader([&]() {
        auto fn = reinterpret_cast<BOOL(WINAPI*)(LPPOINT)>(g_mock.detourGetCursorPos);
        assert(fn != nullptr);
        while (!tapDone.load(std::memory_order_acquire))
        {
            POINT p{};
            assert(fn(&p) != FALSE);
            assert(p.x == 999 && p.y == 888);
            Sleep(2);
        }
    });

    auto tapRes = HttpCall(testPort, "POST", "/call",
        R"({"name":"base.tap","arguments":{"x":123,"y":245,"holdMs":140}})", "secret-test-token");
    tapDone.store(true, std::memory_order_release);
    nonUnityReader.join();
    assert(tapRes.statusCode == 200);
    Sleep(30);

    POINT expectedScreen{123, 245};
    ClientToScreen(g_mock.unityHwnd.load(), &expectedScreen);

    {
        std::lock_guard<std::mutex> lock(g_mock.msgMutex);
        bool sawDown = false, sawUp = false;
        for (const auto& m : g_mock.messages)
        {
            if (m.msg == WM_LBUTTONDOWN && m.x == 123 && m.y == 245)
            {
                sawDown = true;
                assert(m.spoofedCursor.x == expectedScreen.x && m.spoofedCursor.y == expectedScreen.y);
                assert(m.spoofedForeground == g_mock.unityHwnd.load());
                assert(m.spoofedWindowAtPoint == g_mock.unityHwnd.load());
                assert((m.keyState & 0x8000) != 0);
                assert((m.asyncKeyState & 0x8000) != 0);
            }
            if (m.msg == WM_LBUTTONUP && m.x == 123 && m.y == 245)
            {
                sawUp = true;
                assert(m.spoofedCursor.x == expectedScreen.x && m.spoofedCursor.y == expectedScreen.y);
                assert(m.spoofedForeground == g_mock.unityHwnd.load());
                assert(m.spoofedWindowAtPoint == g_mock.unityHwnd.load());
                assert(m.keyState == 0);
            }
        }
        assert(sawDown && sawUp);
        g_mock.messages.clear();
    }

    auto textRes = HttpCall(testPort, "POST", "/input/text", R"({"text":"Ab1"})", "secret-test-token");
    assert(textRes.statusCode == 200);
    auto bsRes = HttpCall(testPort, "POST", "/input/backspace", R"({"count":2})", "secret-test-token");
    assert(bsRes.statusCode == 200);
    Sleep(30);
    {
        std::lock_guard<std::mutex> lock(g_mock.msgMutex);
        std::string typed;
        int bsChar = 0;
        int bsDown = 0;
        for (const auto& m : g_mock.messages)
        {
            if (m.msg == WM_CHAR)
            {
                if (m.wParam == L'\b')
                    ++bsChar;
                else
                    typed.push_back(static_cast<char>(m.wParam));
            }
            if (m.msg == WM_KEYDOWN && m.wParam == VK_BACK) ++bsDown;
        }
        assert(typed == "Ab1");
        assert(bsDown == 2 && bsChar == 2);
        g_mock.messages.clear();
    }

    auto badExit = HttpCall(testPort, "POST", "/lifecycle/exit", R"({"pid":99999999})", "secret-test-token");
    assert(badExit.statusCode == 409);
    auto dryExit = HttpCall(testPort, "POST", "/lifecycle/exit",
        R"({"installDir":"C:\\mock","dryRun":true})", "secret-test-token");
    assert(dryExit.statusCode == 200);
    assert(dryExit.body.find("\"ok\":true") != std::string::npos);

    auto swipeRes = HttpCall(testPort, "POST", "/input/swipe",
        R"({"x1":100,"y1":500,"x2":100,"y2":200,"durationMs":80,"holdMs":80,"fps":60})", "secret-test-token");
    assert(swipeRes.statusCode == 200);
    Sleep(30);
    {
        std::lock_guard<std::mutex> lock(g_mock.msgMutex);
        int moveCount = 0;
        bool sawEndUp = false;
        for (const auto& m : g_mock.messages)
        {
            if (m.msg == WM_MOUSEMOVE) ++moveCount;
            if (m.msg == WM_LBUTTONUP && m.x == 100 && m.y == 200) sawEndUp = true;
        }
        assert(moveCount >= 4 && sawEndUp);
    }
    std::printf("[PASS] VirtualInput tap (via base.tap) & swipe (via /input/swipe)\n");

    // 6. Frame provider delegation on GET /frame.raw and alias GET /frame/bgr
    {
        GakuAutoToolsFrameProviderV1 fp{};
        fp.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
        fp.structSize = sizeof(fp);
        fp.ownerPluginId = "screenshotmanager";
        fp.captureBgr24 = &MockCaptureBgr24Provider;
        assert(g_mock.registry.registerFrameProvider(g_mock.registry.context, &fp) == GAKU_OK);
    }

    auto frameRaw = HttpCall(testPort, "GET", "/frame.raw?width=4&height=2", "", "secret-test-token");
    assert(frameRaw.statusCode == 200);
    assert(frameRaw.headers.find("X-Frame-Width: 4") != std::string::npos);
    assert(frameRaw.headers.find("X-Frame-Height: 2") != std::string::npos);
    assert(frameRaw.headers.find("X-Frame-Format: bgr24") != std::string::npos);
    assert(frameRaw.headers.find("X-Unity-Frame: 99") != std::string::npos);
    assert(frameRaw.headers.find("X-Frame-Source: screenshotmanager") != std::string::npos);
    assert(frameRaw.body.size() == 4u * 2u * 3u);
    const auto* px = reinterpret_cast<const uint8_t*>(frameRaw.body.data());
    assert(px[0] == 10 && px[1] == 20 && px[2] == 30);
    assert(px[3] == 11 && px[4] == 20 && px[5] == 30);
    assert(px[12] == 10 && px[13] == 21 && px[14] == 30);

    auto frameAlias = HttpCall(testPort, "GET", "/frame/bgr?width=4&height=2", "", "secret-test-token");
    assert(frameAlias.statusCode == 200);
    assert(frameAlias.headers.find("X-Frame-Source: screenshotmanager") != std::string::npos);
    assert(frameAlias.body == frameRaw.body);

    // Still NO Present hook acquired while frame provider is active (6 VirtualInput + 6 WindowGuard)
    {
        std::lock_guard<std::mutex> lock(g_mock.hookMutex);
        assert(g_mock.hooks.size() == 12);
    }

    // 7. Unregister frame provider -> lazy self-owned Present hook acquired on /frame.raw
    assert(g_mock.registry.unregisterFrameProvider(g_mock.registry.context, "screenshotmanager") == GAKU_OK);
    auto frameFallback = HttpCall(testPort, "GET", "/frame.raw?width=4&height=2", "", "secret-test-token");
    // No real DXGI swapchain renders to the test window, so it times out cleanly with 503 after acquiring Present hook
    assert(frameFallback.statusCode == 503);
    {
        std::lock_guard<std::mutex> lock(g_mock.hookMutex);
        // Lazy Present hook was acquired (6 VirtualInput + 6 WindowGuard + 1 Present)
        assert(g_mock.hooks.size() == 13);
    }
    auto statusAfter = HttpCall(testPort, "GET", "/status", "", "secret-test-token");
    assert(statusAfter.statusCode == 200);
    assert(statusAfter.body.find("\"hookInstalled\":true") != std::string::npos);
    assert(statusAfter.body.find("\"windowGuard\":") != std::string::npos);
    assert(statusAfter.body.find("\"audioMute\":") != std::string::npos);
    assert(statusAfter.body.find("\"agent\":") != std::string::npos);
    assert(statusAfter.body.find("\"totalRequests\":") != std::string::npos);
    assert(desc.onDesktopUi != nullptr);
    desc.onDesktopUi(pluginState);
    assert(g_mock.languageCalls.load(std::memory_order_relaxed) == 1);
    assert(g_mock.desktopUiBindCalls.load(std::memory_order_relaxed) == 1);
    std::printf("[PASS] Frame provider delegation, Agent telemetry, DesktopUi callback (GAKU_SERVICE_LANGUAGE) & lazy PresentCapture fallback\n");

    // 7b. WindowGuard (no-focus HWND_BOTTOM + taskbar ex-style) & AudioMuteGuard HTTP routes
    {
        // Strip WS_EX_APPWINDOW / add WS_EX_TOOLWINDOW on mock Unity window, then call ensureTaskbar
        const HWND uh = g_mock.unityHwnd.load();
        SetWindowLongPtrW(uh, GWL_EXSTYLE, (GetWindowLongPtrW(uh, GWL_EXSTYLE) & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW);

        auto wgEnable = HttpCall(testPort, "POST", "/window/guard",
            R"({"keepBottom":true,"sendToBottom":true,"ensureTaskbar":true})", "secret-test-token");
        assert(wgEnable.statusCode == 200);
        assert(wgEnable.body.find("\"keepBottom\":true") != std::string::npos);
        assert(wgEnable.body.find("\"taskbarRefreshed\":true") != std::string::npos);

        const LONG_PTR exAfter = GetWindowLongPtrW(uh, GWL_EXSTYLE);
        assert((exAfter & WS_EX_APPWINDOW) != 0);
        assert((exAfter & WS_EX_TOOLWINDOW) == 0);

        g_mock.origShowWindowCalls = 0;
        g_mock.lastOrigShowCmd = -1;
        g_mock.origSetForegroundCalls = 0;
        g_mock.origSetWindowPosCalls = 0;
        g_mock.lastOrigInsertAfter = nullptr;
        g_mock.lastOrigSwpFlags = 0;

        auto showDetour = reinterpret_cast<BOOL(WINAPI*)(HWND, int)>(g_mock.detourShowWindow);
        auto fgDetour = reinterpret_cast<BOOL(WINAPI*)(HWND)>(g_mock.detourSetForegroundWindow);
        auto swpDetour = reinterpret_cast<BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT)>(g_mock.detourSetWindowPos);
        assert(showDetour && fgDetour && swpDetour);

        showDetour(uh, SW_SHOW);
        assert(g_mock.origShowWindowCalls == 1);
        assert(g_mock.lastOrigShowCmd == SW_SHOWNOACTIVATE);

        fgDetour(uh);
        assert(g_mock.origSetForegroundCalls == 0);

        swpDetour(uh, HWND_TOP, 0, 0, 100, 100, SWP_NOMOVE | SWP_NOSIZE);
        assert(g_mock.lastOrigInsertAfter == HWND_BOTTOM);
        assert((g_mock.lastOrigSwpFlags & SWP_NOACTIVATE) != 0);

        auto wgDisable = HttpCall(testPort, "POST", "/window/guard", R"({"keepBottom":false})", "secret-test-token");
        assert(wgDisable.statusCode == 200);
        assert(wgDisable.body.find("\"keepBottom\":false") != std::string::npos);

        auto muteOn = HttpCall(testPort, "POST", "/audio/mute", R"({"muted":true})", "secret-test-token");
        assert(muteOn.statusCode == 200);
        assert(muteOn.body.find("\"muted\":true") != std::string::npos);

        auto muteOff = HttpCall(testPort, "POST", "/audio/mute", R"({"muted":false})", "secret-test-token");
        assert(muteOff.statusCode == 200);
        assert(muteOff.body.find("\"muted\":false") != std::string::npos);

        // Config env override verification
        SetEnvironmentVariableW(L"GAKU_AUTOTOOLS_KEEP_BOTTOM", L"1");
        SetEnvironmentVariableW(L"GAKU_AUTOTOOLS_MUTE", L"true");
        std::string cfgErr;
        const GakuAutoTools::AutoToolsConfig parsedCfg = GakuAutoTools::LoadConfig({}, cfgErr);
        assert(parsedCfg.keepBottomOnStartup);
        assert(parsedCfg.muteOnStartup);
        SetEnvironmentVariableW(L"GAKU_AUTOTOOLS_KEEP_BOTTOM", nullptr);
        SetEnvironmentVariableW(L"GAKU_AUTOTOOLS_MUTE", nullptr);
    }
    std::printf("[PASS] WindowGuard (taskbar fix + keep-bottom hooks), AudioMuteGuard & Config env flags\n");

    // 7b. Structured examState serialization (unavailable and runtime_model) & windowMinimized status field
    {
        auto stAfter = HttpCall(testPort, "GET", "/status", "", "secret-test-token");
        assert(stAfter.statusCode == 200);
        assert(stAfter.body.find("\"windowMinimized\":false") != std::string::npos);

        GakuAutoTools::UiSnapshot snapUnavail;
        snapUnavail.runtimeReady = true;
        snapUnavail.snapshotSeq = 7;
        snapUnavail.topScreen = "ExamScreenPresenter";
        snapUnavail.examState.present = true;
        snapUnavail.examState.available = false;
        snapUnavail.examState.sourceKind = "unavailable";
        snapUnavail.examState.reason = "runtime_model_not_resolved";
        const std::string j1 = snapUnavail.ToJson(false);
        assert(j1.find("\"examState\":{\"available\":false,\"sourceKind\":\"unavailable\"") != std::string::npos);

        GakuAutoTools::UiSnapshot snapOk;
        snapOk.runtimeReady = true;
        snapOk.snapshotSeq = 8;
        snapOk.topScreen = "ExamScreenPresenter";
        snapOk.examState.present = true;
        snapOk.examState.available = true;
        snapOk.examState.sourceKind = "runtime_model";
        snapOk.examState.examInstanceId = "exam-0x1234";
        snapOk.examState.stateSeq = 3;
        snapOk.examState.remainingTurns = 9;
        snapOk.examState.hp = 17;
        snapOk.examState.score = 0;
        snapOk.examState.stable = true;
        const std::string j2 = snapOk.ToJson(false);
        assert(j2.find("\"sourceKind\":\"runtime_model\"") != std::string::npos);
        assert(j2.find("\"stateSeq\":3") != std::string::npos);
        assert(j2.find("\"remainingTurns\":9") != std::string::npos);
        assert(j2.find("\"hp\":17") != std::string::npos);
        assert(j2.find("\"score\":0") != std::string::npos);
    }

    if (!exportPath.empty())
    {
        const std::string rawJson = RunVectorExportsAndPerf(testPort, "secret-test-token", perfRuns);
        FILE* fp = nullptr;
        fopen_s(&fp, exportPath.c_str(), "wb");
        assert(fp != nullptr);
        const size_t written = std::fwrite(rawJson.data(), 1, rawJson.size(), fp);
        std::fclose(fp);
        assert(written == rawJson.size());
        std::printf("[PASS] Exported raw protocol vectors to %s (%zu bytes)\n", exportPath.c_str(), rawJson.size());
    }

    // 8. Unregister owner removes dynamic plugin tools
    assert(g_mock.registry.unregisterOwner(g_mock.registry.context, "gakumotion") == GAKU_OK);
    auto toolsAfter = HttpCall(testPort, "GET", "/tools", "", "secret-test-token");
    assert(toolsAfter.body.find("\"motion.load\"") == std::string::npos);
    assert(toolsAfter.body.find("\"base.status\"") != std::string::npos);

    // 9. Clean shutdown releases all hooks (including lazy Present hook)
    desc.shutdown(pluginState);
    assert(g_mock.hooks.empty());

    stopWindow.store(true, std::memory_order_release);
    unityThread.join();
    FreeLibrary(mod);
    WSACleanup();
    std::printf("[PASS] All native GakuAutoTools tests passed!\n");
    return 0;
}
