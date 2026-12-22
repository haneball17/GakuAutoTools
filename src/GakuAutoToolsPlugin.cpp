// SPDX-License-Identifier: MIT
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

// Winsock2 MUST precede windows.h / GakuPaths.hpp
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "../include/GakuPlugin.h"
#include "../include/GakuPluginMetadata.h"
#include "../include/GakuLanguage.h"
#include "../include/GakuPaths.hpp"
#include "../include/GakuLifecycle.h"
#include "../include/GakuAutoToolsRegistry.h"
#include "Config.hpp"
#include "AgentTelemetry.hpp"
#include "AudioMuteGuard.hpp"
#include "DesktopUiPanel.hpp"
#include "HttpServer.hpp"
#include "Il2CppUiProbe.hpp"
#include "JsonWriter.hpp"
#include "MainThread.hpp"
#include "PresentCapture.hpp"
#include "ToolRegistry.hpp"
#include "VirtualInput.hpp"
#include "WindowGuard.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using namespace GakuAutoTools;

    std::string QueryProcessStartTimeString()
    {
        FILETIME ct{}, et{}, kt{}, ut{};
        if (!GetProcessTimes(GetCurrentProcess(), &ct, &et, &kt, &ut))
            return {};
        const uint64_t ft = (static_cast<uint64_t>(ct.dwHighDateTime) << 32) |
                            static_cast<uint64_t>(ct.dwLowDateTime);
        return ft > 0 ? std::to_string(ft) : std::string{};
    }

    std::string NormalizeDirForMatch(const std::string& raw)
    {
        if (raw.empty()) return {};
        std::filesystem::path p(raw);
        std::string norm = p.lexically_normal().string();
        while (norm.size() > 3 && (norm.back() == '\\' || norm.back() == '/'))
            norm.pop_back();
        for (char& ch : norm)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return norm;
    }

    struct PluginState
    {
        GakuHostApi host{};
        GakuLogService log{};
        GakuRuntimeService runtime{};
        GakuMainThreadService mainThread{};
        GakuHookService hooks{};
        GakuPathsV1 paths{};
        GakuLifecycleServiceV1 lifecycle{};
        GakuDesktopUiService desktopUi{};
        GakuAppearanceService appearance{};
        GakuLanguageServiceV1 language{};
        bool hasHooks{false};
        bool hasPaths{false};
        bool hasLifecycle{false};
        bool hasDesktopUi{false};
        bool hasAppearance{false};
        bool hasLanguage{false};

        AutoToolsConfig config{};
        VirtualInput virtualInput;
        WindowGuard windowGuard;
        AudioMuteGuard audioMute;
        Il2CppUiProbe uiProbe;
        ToolRegistry toolRegistry;
        PresentCapture presentCapture;
        HttpServer httpServer;
        AgentTelemetry telemetry;

        std::atomic<bool> shuttingDown{false};
        std::atomic<bool> runtimeNotified{false};
        std::atomic<uint64_t> ticks{0};
        std::atomic<uint64_t> actorTicks{0};

        void Log(GakuLogLevel level, const std::string& msg) const
        {
            if (log.write)
                log.write(log.context, level, msg.c_str());
        }
    };

    bool ParseJsonObjectBody(const std::string& body, GakuMotion::jsonlite::Value& out, std::string& outErr)
    {
        if (body.empty())
        {
            out.type = GakuMotion::jsonlite::Type::Object;
            return true;
        }
        if (!GakuMotion::jsonlite::ParseText(body, out, outErr))
            return false;
        if (!out.IsObject())
        {
            outErr = "JSON root must be an object";
            return false;
        }
        return true;
    }

    std::string MakeErr(const std::string& msg)
    {
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", false);
        j.KvString("error", msg);
        j.EndObject();
        return j.Take();
    }

    GakuStatus WriteToolResultBuffer(const std::string& json,
                                     uint32_t responseCapacity,
                                     char* responseJson,
                                     uint32_t* requiredBytes) noexcept
    {
        const uint32_t needed = static_cast<uint32_t>(json.size() + 1u);
        if (requiredBytes) *requiredBytes = needed;
        if (!responseJson || responseCapacity < needed)
            return GAKU_E_SIZE;
        std::memcpy(responseJson, json.data(), json.size());
        responseJson[json.size()] = '\0';
        return GAKU_OK;
    }

    std::string BuildStatusJson(const PluginState& state)
    {
        int cw = 0, ch = 0;
        const bool hasWin = state.virtualInput.GetClientSize(cw, ch);
        const std::string procStart = QueryProcessStartTimeString();
        const bool vInputReady = hasWin && state.virtualInput.HooksInstalled();
        const bool textReady = hasWin;
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvString("plugin", "gaku.autotools");
        j.KvString("version", kPluginVersion);
        j.KvUInt("port", state.httpServer.BoundPort());
        j.KvUInt("pid", static_cast<uint64_t>(GetCurrentProcessId()));
        if (!procStart.empty()) j.KvString("processStartTime", procStart);
        j.KvBool("windowFound", hasWin);
        j.KvInt("clientWidth", cw);
        j.KvInt("clientHeight", ch);
        j.KvBool("runtimeReady", state.uiProbe.IsReady());
        j.KvBool("virtualInputHooks", state.virtualInput.HooksInstalled());
        j.KvBool("virtualInputReady", vInputReady);
        j.KvBool("textInputReady", textReady);
        j.KvBool("inputGuard", state.virtualInput.IsInputGuardEnabled());
        j.KvUInt("ticks", state.ticks.load(std::memory_order_relaxed));
        j.KvUInt("actorTicks", state.actorTicks.load(std::memory_order_relaxed));
        j.KvUInt("toolCount", state.toolRegistry.ToolCount());
        {
            j.Key("capabilities");
            j.BeginArray();
            j.String("present_capture");
            j.String("unity_ui_snapshot");
            j.String("virtual_input");
            j.String("virtual_input_ready_signal");
            j.String("input_text");
            j.String("input_backspace");
            j.String("bound_graceful_exit");
            j.String("ui_snapshot_seq");
            j.String("r2_exam_direct");
            j.EndArray();
        }
        {
            const std::string providerOwner = state.toolRegistry.FrameProviderOwner();
            j.Key("frameProvider");
            j.BeginObject();
            j.KvBool("registered", !providerOwner.empty());
            if (!providerOwner.empty()) j.KvString("owner", providerOwner);
            j.EndObject();
        }
        {
            j.Key("presentCapture");
            j.BeginObject();
            j.KvBool("hookInstalled", state.presentCapture.IsHookInstalled());
            j.EndObject();
        }
        {
            const WindowGuardSnapshot wsnap = state.windowGuard.Snapshot();
            auto hexHwnd = [](HWND h) -> std::string {
                if (!h) return "";
                char buf[32]{};
                std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)));
                return std::string(buf);
            };
            j.KvBool("windowMinimized", wsnap.unityMinimized);
            j.Key("windowGuard");
            j.BeginObject();
            j.KvBool("hooksInstalled", wsnap.hooksInstalled);
            j.KvBool("keepBottom", wsnap.keepBottom);
            j.KvBool("unityMinimized", wsnap.unityMinimized);
            j.KvString("unityHwnd", hexHwnd(wsnap.unityHwnd));
            j.KvString("panelHwnd", hexHwnd(wsnap.panelHwnd));
            j.KvString("consoleHwnd", hexHwnd(wsnap.consoleHwnd));
            j.KvUInt("styleEnsureCount", wsnap.styleEnsureCount);
            j.KvUInt("taskbarEnsureCount", wsnap.taskbarEnsureCount);
            j.KvUInt("blockedFocusSteals", wsnap.blockedFocusSteals);
            j.KvUInt("bottomPushCount", wsnap.bottomPushCount);
            j.EndObject();
        }
        {
            const AudioMuteSnapshot asnap = state.audioMute.Snapshot();
            j.Key("audioMute");
            j.BeginObject();
            j.KvBool("initialized", asnap.initialized);
            j.KvBool("muted", asnap.muted);
            j.KvUInt("sessionsUpdated", asnap.sessionsUpdated);
            j.EndObject();
        }
        {
            const AgentTelemetrySnapshot snap = state.telemetry.Snapshot();
            j.Key("agent");
            j.BeginObject();
            j.KvUInt("inFlight", snap.inFlight);
            j.KvUInt("totalRequests", snap.totalRequests);
            j.KvUInt("failedRequests", snap.failedRequests);
            if (snap.hasLastRequest)
            {
                j.KvString("lastMethod", snap.lastRequest.method);
                j.KvString("lastPath", snap.lastRequest.path);
                if (!snap.lastRequest.toolName.empty())
                    j.KvString("lastTool", snap.lastRequest.toolName);
                j.KvInt("lastStatus", snap.lastRequest.httpStatus);
                j.KvUInt("lastElapsedMs", snap.lastRequest.elapsedMs);
            }
            j.EndObject();
        }
        {
            std::string gameRootUtf8, localRootUtf8, pluginsRootUtf8;
            if (state.runtime.gameRoot) GakuPaths::ToUtf8(state.runtime.gameRoot, gameRootUtf8);
            if (state.runtime.localRoot) GakuPaths::ToUtf8(state.runtime.localRoot, localRootUtf8);
            if (state.runtime.pluginsRoot) GakuPaths::ToUtf8(state.runtime.pluginsRoot, pluginsRootUtf8);
            if (!gameRootUtf8.empty() || !localRootUtf8.empty() || !pluginsRootUtf8.empty())
            {
                j.Key("paths");
                j.BeginObject();
                if (!gameRootUtf8.empty()) j.KvString("gameRoot", gameRootUtf8);
                if (!localRootUtf8.empty()) j.KvString("localRoot", localRootUtf8);
                if (!pluginsRootUtf8.empty()) j.KvString("pluginsRoot", pluginsRootUtf8);
                j.EndObject();
            }
        }
        j.EndObject();
        return j.Take();
    }

    std::string ExecuteTap(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const auto* vx = body.Find("x");
        const auto* vy = body.Find("y");
        if (!vx || !vy || !vx->IsNumber() || !vy->IsNumber())
        {
            outHttpStatus = 400;
            return MakeErr("Fields 'x' and 'y' are required numbers");
        }

        const int x = vx->AsInt(0);
        const int y = vy->AsInt(0);
        const int holdMs = body.IntPath("holdMs", 60);
        const bool activate = body.BoolPath("activate", false);

        std::string err;
        if (!state.virtualInput.Tap(x, y, holdMs, activate, err))
        {
            outHttpStatus = 503;
            return MakeErr(err);
        }

        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvInt("x", x);
        j.KvInt("y", y);
        j.KvInt("holdMs", holdMs);
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteSwipe(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const auto* vx1 = body.Find("x1");
        const auto* vy1 = body.Find("y1");
        const auto* vx2 = body.Find("x2");
        const auto* vy2 = body.Find("y2");
        if (!vx1 || !vy1 || !vx2 || !vy2 ||
            !vx1->IsNumber() || !vy1->IsNumber() || !vx2->IsNumber() || !vy2->IsNumber())
        {
            outHttpStatus = 400;
            return MakeErr("Fields x1, y1, x2, y2 are required numbers");
        }

        const int x1 = vx1->AsInt(0);
        const int y1 = vy1->AsInt(0);
        const int x2 = vx2->AsInt(0);
        const int y2 = vy2->AsInt(0);
        const int durationMs = body.IntPath("durationMs", 300);
        const int holdMs = body.IntPath("holdMs", 0);
        const int fps = body.IntPath("fps", 60);
        const bool activate = body.BoolPath("activate", false);

        std::string err;
        if (!state.virtualInput.Swipe(x1, y1, x2, y2, durationMs, holdMs, fps, activate, err))
        {
            outHttpStatus = 503;
            return MakeErr(err);
        }

        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvInt("x1", x1);
        j.KvInt("y1", y1);
        j.KvInt("x2", x2);
        j.KvInt("y2", y2);
        j.KvInt("durationMs", durationMs);
        j.KvInt("holdMs", holdMs);
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteSetInputGuard(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const auto* ven = body.Find("enabled");
        if (!ven || !ven->IsBool())
        {
            outHttpStatus = 400;
            return MakeErr("Field 'enabled' (bool) is required");
        }

        state.virtualInput.SetInputGuard(ven->AsBool(false));
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvBool("enabled", state.virtualInput.IsInputGuardEnabled());
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteWindowResize(PluginState& state, const GakuMotion::jsonlite::Value& body,
                                    bool forceExplicitSize, int& outHttpStatus)
    {
        std::pair<int, int> before{0, 0}, after{0, 0};
        std::string err;
        bool ok = false;
        const int w = body.IntPath("width", 0);
        const int h = body.IntPath("height", 0);
        if (forceExplicitSize || (w > 0 && h > 0))
        {
            if (w <= 0 || h <= 0)
            {
                outHttpStatus = 400;
                return MakeErr("Positive 'width' and 'height' required");
            }
            ok = state.virtualInput.ResizeClient(w, h, before, after, err);
        }
        else
        {
            ok = state.virtualInput.FitWindow9x16(before, after, err);
        }
        if (!ok)
        {
            outHttpStatus = 503;
            return MakeErr(err);
        }

        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.Key("before"); j.BeginArray(); j.Int(before.first); j.Int(before.second); j.EndArray();
        j.Key("after"); j.BeginArray(); j.Int(after.first); j.Int(after.second); j.EndArray();
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteWindowGuard(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        if (const auto* vKeep = body.Find("keepBottom"))
        {
            if (!vKeep->IsBool())
            {
                outHttpStatus = 400;
                return MakeErr("Field 'keepBottom' must be a bool");
            }
            state.windowGuard.SetKeepBottom(vKeep->AsBool(false));
        }

        const bool sendToBottom = body.BoolPath("sendToBottom", false);
        const bool focus = body.BoolPath("focus", false);
        const bool ensureTaskbar = body.BoolPath("ensureTaskbar", false);
        const std::string target = body.StringPath("target", "game");

        bool sentBottom = false;
        bool focused = false;
        bool taskbarRefreshed = false;

        if (sendToBottom)
            sentBottom = state.windowGuard.SendAllToBottom(true);
        if (focus && !sendToBottom)
            focused = state.windowGuard.FocusManagedWindow(target);
        if (ensureTaskbar)
            taskbarRefreshed = state.windowGuard.RequestTaskbarRefreshNow();

        const WindowGuardSnapshot wsnap = state.windowGuard.Snapshot();
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvBool("hooksInstalled", wsnap.hooksInstalled);
        j.KvBool("keepBottom", wsnap.keepBottom);
        j.KvBool("sentToBottom", sentBottom);
        j.KvBool("focused", focused);
        j.KvBool("taskbarRefreshed", taskbarRefreshed);
        j.KvUInt("styleEnsureCount", wsnap.styleEnsureCount);
        j.KvUInt("taskbarEnsureCount", wsnap.taskbarEnsureCount);
        j.KvUInt("blockedFocusSteals", wsnap.blockedFocusSteals);
        j.KvUInt("bottomPushCount", wsnap.bottomPushCount);
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteAudioMute(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const auto* vMuted = body.Find("muted");
        if (!vMuted || !vMuted->IsBool())
        {
            outHttpStatus = 400;
            return MakeErr("Field 'muted' (bool) is required");
        }
        state.audioMute.SetMuted(vMuted->AsBool(false));
        const AudioMuteSnapshot asnap = state.audioMute.Snapshot();
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvBool("muted", asnap.muted);
        j.KvUInt("sessionsUpdated", asnap.sessionsUpdated);
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteTypeText(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const auto* vText = body.Find("text");
        if (!vText || !vText->IsString() || vText->stringValue.empty())
        {
            outHttpStatus = 400;
            return MakeErr("Field 'text' (non-empty string) is required");
        }
        const bool activate = body.BoolPath("activate", false);
        std::string err;
        if (!state.virtualInput.TypeText(vText->stringValue, activate, err))
        {
            outHttpStatus = err.find("not allowed") != std::string::npos ? 400 : 503;
            return MakeErr(err);
        }
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvUInt("length", static_cast<uint64_t>(vText->stringValue.size()));
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteBackspace(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const int count = body.IntPath("count", 1);
        if (count < 0)
        {
            outHttpStatus = 400;
            return MakeErr("Field 'count' must be >= 0");
        }
        const bool activate = body.BoolPath("activate", false);
        std::string err;
        if (!state.virtualInput.Backspace(count, activate, err))
        {
            outHttpStatus = 503;
            return MakeErr(err);
        }
        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvInt("count", (std::min)(count, 64));
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    std::string ExecuteGracefulExit(PluginState& state, const GakuMotion::jsonlite::Value& body, int& outHttpStatus)
    {
        const DWORD selfPid = GetCurrentProcessId();
        if (const auto* vPid = body.Find("pid"); vPid && !vPid->IsNull())
        {
            if (!vPid->IsNumber() || vPid->AsInt(-1) != static_cast<int64_t>(selfPid))
            {
                outHttpStatus = 409;
                return MakeErr("session_mismatch: pid mismatch");
            }
        }
        const std::string wantStart = body.StringPath("startTime", "");
        if (!wantStart.empty())
        {
            const std::string selfStart = QueryProcessStartTimeString();
            if (selfStart.empty() || wantStart != selfStart)
            {
                outHttpStatus = 409;
                return MakeErr("session_mismatch: startTime mismatch");
            }
        }
        const std::string wantDir = body.StringPath("installDir", "");
        if (!wantDir.empty() && state.runtime.gameRoot)
        {
            std::string gameRootUtf8;
            if (GakuPaths::ToUtf8(state.runtime.gameRoot, gameRootUtf8) && !gameRootUtf8.empty())
            {
                if (NormalizeDirForMatch(wantDir) != NormalizeDirForMatch(gameRootUtf8))
                {
                    outHttpStatus = 409;
                    return MakeErr("session_mismatch: installDir mismatch");
                }
            }
        }

        std::vector<HWND> hwnds;
        if (HWND mainWin = state.virtualInput.FindUnityWindow())
            hwnds.push_back(mainWin);

        struct EnumCtx
        {
            DWORD pid;
            std::vector<HWND>* list;
        } ctx{selfPid, &hwnds};

        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            DWORD winPid = 0;
            GetWindowThreadProcessId(hwnd, &winPid);
            if (winPid == c->pid && GetWindow(hwnd, GW_OWNER) == nullptr)
            {
                if (std::find(c->list->begin(), c->list->end(), hwnd) == c->list->end())
                    c->list->push_back(hwnd);
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));

        int posted = 0;
        const bool skipPostForTest = body.BoolPath("dryRun", false);
        for (HWND hwnd : hwnds)
        {
            if (!skipPostForTest && IsWindow(hwnd))
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            ++posted;
        }

        Json::Builder j;
        j.BeginObject();
        j.KvBool("ok", true);
        j.KvUInt("pid", static_cast<uint64_t>(selfPid));
        j.KvInt("postedWindows", posted);
        j.KvBool("closing", !skipPostForTest);
        j.EndObject();
        outHttpStatus = 200;
        return j.Take();
    }

    GakuStatus InvokeBaseTool(PluginState* state,
                              const char* argsJson,
                              uint32_t responseCapacity,
                              char* responseJson,
                              uint32_t* requiredBytes,
                              int toolKind)
    {
        if (!state) return GAKU_E_INVALID_ARGUMENT;

        GakuMotion::jsonlite::Value args;
        std::string parseErr;
        if (!ParseJsonObjectBody(argsJson ? std::string(argsJson) : std::string{}, args, parseErr))
        {
            WriteToolResultBuffer(MakeErr(parseErr), responseCapacity, responseJson, requiredBytes);
            return GAKU_E_INVALID_ARGUMENT;
        }

        int httpStatus = 200;
        std::string outJson;
        switch (toolKind)
        {
        case 0: // base.status
            outJson = BuildStatusJson(*state);
            break;
        case 1: // base.ui_snapshot (runs on main thread via ToolRegistry)
        {
            if (!state->config.enableUiProbe)
            {
                outJson = MakeErr("UI probe disabled by configuration");
                WriteToolResultBuffer(outJson, responseCapacity, responseJson, requiredBytes);
                return GAKU_E_UNAVAILABLE;
            }
            const std::string filter = args.StringPath("filter", "");
            const bool includeButtons = args.BoolPath("includeButtons", true);
            int cw = 0, ch = 0;
            state->virtualInput.GetClientSize(cw, ch);
            UiSnapshot snap = state->uiProbe.CaptureSnapshot(cw, ch, filter);
            snap.ticks = state->ticks.load(std::memory_order_relaxed);
            outJson = snap.ToJson(includeButtons);
            break;
        }
        case 2: // base.tap
            outJson = ExecuteTap(*state, args, httpStatus);
            break;
        case 3: // base.swipe
            outJson = ExecuteSwipe(*state, args, httpStatus);
            break;
        case 4: // base.set_input_guard
            outJson = ExecuteSetInputGuard(*state, args, httpStatus);
            break;
        case 5: // base.fit_window
            outJson = ExecuteWindowResize(*state, args, false, httpStatus);
            break;
        case 6: // base.resize_window
            outJson = ExecuteWindowResize(*state, args, true, httpStatus);
            break;
        case 7: // base.set_window_guard
            outJson = ExecuteWindowGuard(*state, args, httpStatus);
            break;
        case 8: // base.set_mute
            outJson = ExecuteAudioMute(*state, args, httpStatus);
            break;
        case 9: // base.input_text
            outJson = ExecuteTypeText(*state, args, httpStatus);
            break;
        case 10: // base.input_backspace
            outJson = ExecuteBackspace(*state, args, httpStatus);
            break;
        case 11: // base.graceful_exit
            outJson = ExecuteGracefulExit(*state, args, httpStatus);
            break;
        default:
            return GAKU_E_INVALID_ARGUMENT;
        }

        const GakuStatus writeSt = WriteToolResultBuffer(outJson, responseCapacity, responseJson, requiredBytes);
        if (writeSt != GAKU_OK) return writeSt;
        if (httpStatus == 400) return GAKU_E_INVALID_ARGUMENT;
        if (httpStatus == 409) return GAKU_E_CONFLICT;
        if (httpStatus == 503) return GAKU_E_UNAVAILABLE;
        return GAKU_OK;
    }

    GakuStatus ToolBaseStatus(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 0);
    }
    GakuStatus ToolBaseUiSnapshot(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 1);
    }
    GakuStatus ToolBaseTap(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 2);
    }
    GakuStatus ToolBaseSwipe(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 3);
    }
    GakuStatus ToolBaseSetInputGuard(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 4);
    }
    GakuStatus ToolBaseFitWindow(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 5);
    }
    GakuStatus ToolBaseResizeWindow(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 6);
    }
    GakuStatus ToolBaseSetWindowGuard(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 7);
    }
    GakuStatus ToolBaseSetMute(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 8);
    }
    GakuStatus ToolBaseInputText(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 9);
    }
    GakuStatus ToolBaseInputBackspace(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 10);
    }
    GakuStatus ToolBaseGracefulExit(void* ud, const char* a, uint32_t c, char* r, uint32_t* req)
    {
        return InvokeBaseTool(static_cast<PluginState*>(ud), a, c, r, req, 11);
    }

    void RegisterBaseTools(PluginState& state)
    {
        struct BaseToolDef
        {
            const char* name;
            const char* description;
            const char* schema;
            uint32_t thread;
            GakuAutoToolsInvokeFn invoke;
        };
        static const BaseToolDef kBaseTools[] = {
            {
                "base.status",
                "Query GakuAutoTools runtime, window dimensions, virtual input hooks, and registry status.",
                R"({"type":"object","properties":{}})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseStatus
            },
            {
                "base.ui_snapshot",
                "Capture active visible Unity UI texts and buttons on the main thread.",
                R"({"type":"object","properties":{"filter":{"type":"string","default":""},"includeButtons":{"type":"boolean","default":true}}})",
                GAKU_AUTOTOOLS_THREAD_MAIN,
                &ToolBaseUiSnapshot
            },
            {
                "base.tap",
                "Send an in-process virtual cursor tap at client coordinates (x, y).",
                R"({"type":"object","properties":{"x":{"type":"integer"},"y":{"type":"integer"},"holdMs":{"type":"integer","default":60},"activate":{"type":"boolean","default":false}},"required":["x","y"]})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseTap
            },
            {
                "base.swipe",
                "Send an in-process virtual cursor swipe from (x1, y1) to (x2, y2).",
                R"({"type":"object","properties":{"x1":{"type":"integer"},"y1":{"type":"integer"},"x2":{"type":"integer"},"y2":{"type":"integer"},"durationMs":{"type":"integer","default":300},"holdMs":{"type":"integer","default":0},"fps":{"type":"integer","default":60},"activate":{"type":"boolean","default":false}},"required":["x1","y1","x2","y2"]})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseSwipe
            },
            {
                "base.set_input_guard",
                "Enable or disable suppression of physical VK_LBUTTON polling on the Unity thread.",
                R"({"type":"object","properties":{"enabled":{"type":"boolean"}},"required":["enabled"]})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseSetInputGuard
            },
            {
                "base.fit_window",
                "Resize the Unity game client area in-process to fit the display work area at 9:16.",
                R"({"type":"object","properties":{}})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseFitWindow
            },
            {
                "base.resize_window",
                "Resize the Unity game client area in-process to explicit width and height.",
                R"({"type":"object","properties":{"width":{"type":"integer"},"height":{"type":"integer"}},"required":["width","height"]})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseResizeWindow
            },
            {
                "base.set_window_guard",
                "Control keep-bottom no-focus guard, send windows to bottom, focus a managed window, or refresh the taskbar tab.",
                R"({"type":"object","properties":{"keepBottom":{"type":"boolean"},"sendToBottom":{"type":"boolean"},"focus":{"type":"boolean"},"ensureTaskbar":{"type":"boolean"},"target":{"type":"string","enum":["game","panel","console"]}}})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseSetWindowGuard
            },
            {
                "base.set_mute",
                "Mute or unmute all WASAPI audio sessions belonging to the game process and its children.",
                R"({"type":"object","properties":{"muted":{"type":"boolean"}},"required":["muted"]})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseSetMute
            },
            {
                "base.input_text",
                "Send UTF-8 text characters cleanly to the focused Unity input field without stealing foreground focus.",
                R"({"type":"object","properties":{"text":{"type":"string"},"activate":{"type":"boolean","default":false}},"required":["text"]})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseInputText
            },
            {
                "base.input_backspace",
                "Send Backspace key presses to the Unity window.",
                R"({"type":"object","properties":{"count":{"type":"integer","default":1},"activate":{"type":"boolean","default":false}}})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseInputBackspace
            },
            {
                "base.graceful_exit",
                "Gracefully close the bound game process via WM_CLOSE after verifying PID, startTime, and installDir.",
                R"({"type":"object","properties":{"pid":{"type":"integer"},"startTime":{"type":"string"},"installDir":{"type":"string"},"dryRun":{"type":"boolean","default":false}}})",
                GAKU_AUTOTOOLS_THREAD_ANY,
                &ToolBaseGracefulExit
            },
        };

        for (const auto& def : kBaseTools)
        {
            GakuAutoToolsToolDescV1 desc{};
            desc.abiVersion = GAKU_AUTOTOOLS_REGISTRY_VERSION;
            desc.structSize = sizeof(GakuAutoToolsToolDescV1);
            desc.ownerPluginId = "gaku.autotools";
            desc.name = def.name;
            desc.description = def.description;
            desc.inputSchemaJson = def.schema;
            desc.executionThread = def.thread;
            desc.invoke = def.invoke;
            desc.userData = &state;
            state.toolRegistry.RegisterTool(&desc);
        }
    }

    HttpResponse HandleHttpCore(PluginState& state, const HttpRequest& req, std::string& outToolName)
    {
        if (req.method == "GET" && req.path == "/health")
        {
            int cw = 0, ch = 0;
            const bool hasWin = state.virtualInput.GetClientSize(cw, ch);
            Json::Builder j;
            j.BeginObject();
            j.KvBool("ok", !state.shuttingDown.load(std::memory_order_acquire));
            j.KvString("plugin", "gaku.autotools");
            j.KvString("version", kPluginVersion);
            j.KvUInt("port", state.httpServer.BoundPort());
            j.KvBool("windowFound", hasWin);
            j.KvInt("clientWidth", cw);
            j.KvInt("clientHeight", ch);
            j.KvBool("runtimeReady", state.uiProbe.IsReady());
            j.KvBool("virtualInputHooks", state.virtualInput.HooksInstalled());
            j.KvBool("inputGuard", state.virtualInput.IsInputGuardEnabled());
            j.KvBool("keepBottom", state.windowGuard.IsKeepBottomEnabled());
            j.KvBool("muted", state.audioMute.IsMuted());
            j.KvUInt("ticks", state.ticks.load(std::memory_order_relaxed));
            j.EndObject();
            return HttpResponse::Json(200, j.Take());
        }

        if (req.method == "GET" && req.path == "/status")
        {
            return HttpResponse::Json(200, BuildStatusJson(state));
        }

        if (req.method == "GET" && req.path == "/game/state")
        {
            auto result = std::make_shared<std::string>();
            std::string error;
            if (!RunOnMainThread(state.mainThread, state.shuttingDown, 4000, [&state, result]() {
                    *result = state.uiProbe.CaptureGameState();
                }, error))
                return HttpResponse::Json(503, MakeErr(error));
            if (result->empty())
                return HttpResponse::Json(503, MakeErr("Game state read did not complete"));
            return HttpResponse::Json(200, std::move(*result));
        }

        if (req.method == "GET" && req.path == "/tools")
        {
            return HttpResponse::Json(200, state.toolRegistry.BuildToolsJson());
        }

        if (req.method == "POST" && req.path == "/call")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            const auto* nameVal = body.Find("name");
            if (!nameVal || !nameVal->IsString() || nameVal->stringValue.empty())
                return HttpResponse::Json(400, MakeErr("Field 'name' (non-empty string) is required"));
            outToolName = nameVal->stringValue;

            std::string argsJson = "{}";
            if (const auto* argsVal = body.Find("arguments"); argsVal && !argsVal->IsNull())
            {
                if (!argsVal->IsObject())
                    return HttpResponse::Json(400, MakeErr("Field 'arguments' must be a JSON object"));
                argsJson = SerializeJsonLiteValue(*argsVal);
            }

            int httpStatus = 200;
            std::string respJson;
            state.toolRegistry.InvokeTool(nameVal->stringValue, argsJson, httpStatus, respJson);
            return HttpResponse::Json(httpStatus, std::move(respJson));
        }

        if (req.method == "GET" && req.path == "/exam/probe")
        {
            if (!state.config.enableUiProbe)
                return HttpResponse::Json(503, MakeErr("UI probe disabled by configuration"));
            const int depth = std::clamp(std::atoi(QueryParam(req.query, "depth", "3").c_str()), 1, 4);
            auto outJson = std::make_shared<std::string>();
            std::string mtErr;
            const bool ran = RunOnMainThread(state.mainThread, state.shuttingDown, 4000, [&state, outJson, depth]() {
                *outJson = state.uiProbe.DumpTopScreenModelDiag(depth);
            }, mtErr);
            if (!ran)
                return HttpResponse::Json(503, MakeErr(mtErr));
            return HttpResponse::Json(200, *outJson);
        }

        if (req.method == "GET" && req.path == "/ui/snapshot")
        {
            if (!state.config.enableUiProbe)
                return HttpResponse::Json(503, MakeErr("UI probe disabled by configuration"));

            const std::string filter = QueryParam(req.query, "filter");
            const std::string incBtnStr = QueryParam(req.query, "includeButtons", "1");
            const bool includeButtons = (incBtnStr != "0" && incBtnStr != "false");
            const int rawTimeout = std::atoi(QueryParam(req.query, "timeoutMs", "4000").c_str());
            const uint32_t timeoutMs = static_cast<uint32_t>(std::clamp(rawTimeout > 0 ? rawTimeout : 4000, 500, 10000));

            int cw = 0, ch = 0;
            state.virtualInput.GetClientSize(cw, ch);

            struct UiSnapCtx
            {
                Il2CppUiProbe* probe{nullptr};
                const std::atomic<bool>* shuttingDown{nullptr};
                int cw{0};
                int ch{0};
                std::string filter;
                UiSnapshot snap;
            };
            auto ctx = std::make_shared<UiSnapCtx>();
            ctx->probe = &state.uiProbe;
            ctx->shuttingDown = &state.shuttingDown;
            ctx->cw = cw;
            ctx->ch = ch;
            ctx->filter = filter;

            std::string mtErr;
            const uint64_t snapTicks = state.ticks.load(std::memory_order_relaxed);
            const bool ran = RunOnMainThread(state.mainThread, state.shuttingDown, timeoutMs, [ctx, snapTicks]() {
                if (ctx->shuttingDown && ctx->shuttingDown->load(std::memory_order_acquire))
                    return;
                ctx->snap = ctx->probe->CaptureSnapshot(ctx->cw, ctx->ch, ctx->filter);
                ctx->snap.ticks = snapTicks;
            }, mtErr);
            if (!ran)
                return HttpResponse::Json(503, MakeErr(mtErr));
            return HttpResponse::Json(200, ctx->snap.ToJson(includeButtons));
        }

        if (req.method == "POST" && req.path == "/input/tap")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteTap(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/input/swipe")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteSwipe(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/input/guard")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteSetInputGuard(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/input/text")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteTypeText(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/input/backspace")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteBackspace(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/lifecycle/exit")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteGracefulExit(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && (req.path == "/window/fit" || req.path == "/window/resize"))
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteWindowResize(state, body, req.path == "/window/resize", httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/window/guard")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteWindowGuard(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "POST" && req.path == "/audio/mute")
        {
            GakuMotion::jsonlite::Value body;
            std::string parseErr;
            if (!ParseJsonObjectBody(req.body, body, parseErr))
                return HttpResponse::Json(400, MakeErr(parseErr));

            int httpStatus = 200;
            std::string json = ExecuteAudioMute(state, body, httpStatus);
            return HttpResponse::Json(httpStatus, std::move(json));
        }

        if (req.method == "GET" && (req.path == "/frame.raw" || req.path == "/frame/bgr"))
        {
            const uint32_t reqW = static_cast<uint32_t>((std::max)(0, std::atoi(QueryParam(req.query, "width", "0").c_str())));
            const uint32_t reqH = static_cast<uint32_t>((std::max)(0, std::atoi(QueryParam(req.query, "height", "0").c_str())));

            std::vector<uint8_t> bgr;
            uint32_t outW = 0, outH = 0;
            uint64_t unityFrame = 0;
            std::string source;
            std::string err;

            bool handledByProvider = false;
            const bool providerOk = state.toolRegistry.TryCaptureFrameFromProvider(
                reqW, reqH, bgr, outW, outH, unityFrame, source, handledByProvider, err);
            if (handledByProvider)
            {
                if (!providerOk)
                    return HttpResponse::Json(503, MakeErr(err));
            }
            else
            {
                const WindowGuardSnapshot wsnap = state.windowGuard.Snapshot();
                if (wsnap.unityMinimized)
                    return HttpResponse::Json(503, MakeErr("Unity window is minimized"));
                int cw = 0, ch = 0;
                if (!state.virtualInput.GetClientSize(cw, ch) || cw <= 0 || ch <= 0)
                    return HttpResponse::Json(503, MakeErr("Invalid Unity client rect"));
                if (!state.presentCapture.CaptureBgr24(reqW, reqH, bgr, outW, outH, unityFrame, err))
                    return HttpResponse::Json(503, MakeErr(err));
                source = "present";
            }

            std::string bytes(reinterpret_cast<const char*>(bgr.data()), bgr.size());
            return HttpResponse::Binary(200, std::move(bytes), {
                {"X-Frame-Width", std::to_string(outW)},
                {"X-Frame-Height", std::to_string(outH)},
                {"X-Frame-Format", "bgr24"},
                {"X-Unity-Frame", std::to_string(unityFrame)},
                {"X-Frame-Source", source}
            });
        }

        return HttpResponse::Json(404, MakeErr("Unknown endpoint: " + req.method + " " + req.path));
    }

    HttpResponse HandleHttp(PluginState& state, const HttpRequest& req)
    {
        state.telemetry.BeginRequest();
        const uint64_t t0 = GetTickCount64();
        std::string toolName;
        HttpResponse resp = HttpResponse::Json(500, MakeErr("Internal error"));
        try
        {
            resp = HandleHttpCore(state, req, toolName);
        }
        catch (...)
        {
            const uint64_t t1 = GetTickCount64();
            state.telemetry.EndRequest(req.method, req.path, toolName, 500,
                                       static_cast<uint32_t>(t1 >= t0 ? (t1 - t0) : 0));
            throw;
        }
        const uint64_t t1 = GetTickCount64();
        state.telemetry.EndRequest(req.method, req.path, toolName, resp.statusCode,
                                   static_cast<uint32_t>(t1 >= t0 ? (t1 - t0) : 0));
        return resp;
    }

    GakuStatus Activate(const GakuHostApi* host, void** pluginState)
    {
        if (!host || !pluginState) return GAKU_E_INVALID_ARGUMENT;
        if (host->abiVersion != GAKU_ABI_VERSION ||
            host->structSize < sizeof(GakuHostApi) || !host->queryService)
        {
            return GAKU_E_VERSION;
        }
        if (!host->registerService) return GAKU_E_INVALID_ARGUMENT;

        auto state = std::make_unique<PluginState>();
        state->host = *host;

        GakuStatus st = host->queryService(host->hostContext, GAKU_SERVICE_LOG,
            GAKU_SERVICE_VERSION, sizeof(state->log), &state->log);
        if (st != GAKU_OK) return st;

        st = host->queryService(host->hostContext, GAKU_SERVICE_RUNTIME,
            GAKU_SERVICE_VERSION, sizeof(state->runtime), &state->runtime);
        if (st != GAKU_OK) return st;

        st = host->queryService(host->hostContext, GAKU_SERVICE_MAIN_THREAD,
            GAKU_SERVICE_VERSION, sizeof(state->mainThread), &state->mainThread);
        if (st != GAKU_OK) return st;

        st = host->queryService(host->hostContext, GAKU_SERVICE_HOOKS,
            GAKU_SERVICE_VERSION, sizeof(state->hooks), &state->hooks);
        state->hasHooks = (st == GAKU_OK);
        if (!state->hasHooks && st != GAKU_E_UNAVAILABLE)
        {
            state->Log(GAKU_LOG_WARNING, "[GakuAutoTools] gakuloader.hooks query failed; virtual cursor hooks disabled");
        }

        if (GakuPaths::Query(host, state->paths) == GAKU_OK)
            state->hasPaths = true;

        if (host->queryService(host->hostContext, GAKU_SERVICE_LIFECYCLE,
                GAKU_LIFECYCLE_VERSION, sizeof(state->lifecycle), &state->lifecycle) == GAKU_OK)
            state->hasLifecycle = true;

        if (host->queryService(host->hostContext, GAKU_SERVICE_DESKTOP_UI,
                GAKU_SERVICE_VERSION, sizeof(state->desktopUi), &state->desktopUi) == GAKU_OK &&
            state->desktopUi.abiVersion == GAKU_SERVICE_VERSION &&
            state->desktopUi.structSize >= sizeof(state->desktopUi) &&
            state->desktopUi.bind != nullptr)
        {
            state->hasDesktopUi = true;
        }

        if (host->queryService(host->hostContext, GAKU_SERVICE_APPEARANCE,
                GAKU_SERVICE_VERSION, sizeof(state->appearance), &state->appearance) == GAKU_OK &&
            state->appearance.abiVersion == GAKU_SERVICE_VERSION &&
            state->appearance.structSize >= sizeof(state->appearance) &&
            state->appearance.getAppearance != nullptr)
        {
            state->hasAppearance = true;
        }

        if (host->queryService(host->hostContext, GAKU_SERVICE_LANGUAGE,
                GAKU_LANGUAGE_VERSION, sizeof(state->language), &state->language) == GAKU_OK &&
            state->language.abiVersion == GAKU_LANGUAGE_VERSION &&
            state->language.structSize >= sizeof(state->language) &&
            state->language.getLanguage != nullptr)
        {
            state->hasLanguage = true;
        }

        std::filesystem::path configRoot;
        if (state->hasPaths)
        {
            std::filesystem::path root;
            if (GakuPaths::GetRoot(state->paths, GAKU_PATH_CONFIGS, root) == GAKU_OK)
                configRoot = std::move(root);
        }

        std::string cfgNote;
        state->config = LoadConfig(configRoot, cfgNote);
        if (!cfgNote.empty())
            state->Log(GAKU_LOG_WARNING, "[GakuAutoTools] " + cfgNote);

        state->audioMute.Initialize(state->config.muteOnStartup);

        std::string winErr;
        if (!state->windowGuard.Initialize(state->hasHooks ? &state->hooks : nullptr,
                state->config.keepBottomOnStartup, winErr) || !winErr.empty())
        {
            if (!winErr.empty())
                state->Log(GAKU_LOG_WARNING, "[GakuAutoTools] WindowGuard partial init: " + winErr);
        }

        std::string inputErr;
        if (!state->virtualInput.Initialize(state->hasHooks ? &state->hooks : nullptr,
                state->config.enableVirtualInput && state->hasHooks, inputErr))
        {
            state->Log(GAKU_LOG_WARNING, "[GakuAutoTools] VirtualInput hook init skipped: " + inputErr);
        }

        PluginState* raw = state.get();

        state->toolRegistry.Initialize(&state->mainThread);
        RegisterBaseTools(*raw);

        const GakuAutoToolsRegistryV1 regTable = state->toolRegistry.BuildServiceTable();
        const GakuStatus regStatus = host->registerService(
            host->hostContext, GAKU_SERVICE_AUTOTOOLS_REGISTRY, sizeof(regTable), &regTable);
        if (regStatus != GAKU_OK)
        {
            state->Log(GAKU_LOG_ERROR, "[GakuAutoTools] Failed to register gakuautotools.registry/v1");
            state->virtualInput.Shutdown();
            state->windowGuard.Shutdown();
            state->audioMute.Shutdown();
            return regStatus;
        }

        // Lazy Present capture fallback: NEVER acquires IDXGISwapChain::Present during Activate()
        state->presentCapture.Initialize(
            state->hasHooks ? &state->hooks : nullptr,
            [raw]() -> HWND { return raw->virtualInput.FindUnityWindow(); });

        std::string httpErr;
        if (!state->httpServer.Start(state->config.host, state->config.port, state->config.token,
                [raw](const HttpRequest& req) { return HandleHttp(*raw, req); }, httpErr))
        {
            state->Log(GAKU_LOG_ERROR, "[GakuAutoTools] HttpServer failed to start: " + httpErr);
            state->presentCapture.Shutdown();
            state->virtualInput.Shutdown();
            state->windowGuard.Shutdown();
            state->audioMute.Shutdown();
            return GAKU_E_INTERNAL;
        }

        state->Log(GAKU_LOG_INFO, "[GakuAutoTools] Activated on 127.0.0.1:" +
            std::to_string(state->httpServer.BoundPort()));
        *pluginState = state.release();
        return GAKU_OK;
    }

    void OnRuntimeReady(void* pluginState)
    {
        auto* state = static_cast<PluginState*>(pluginState);
        if (!state || state->shuttingDown.load(std::memory_order_acquire)) return;
        if (state->hasLifecycle && state->lifecycle.isStopping &&
            state->lifecycle.isStopping(state->lifecycle.context))
            return;

        state->runtimeNotified.store(true, std::memory_order_release);
        void* gameAssembly = state->runtime.getGameAssembly ? state->runtime.getGameAssembly() : nullptr;
        if (!gameAssembly) return;

        std::string note;
        if (state->uiProbe.Initialize(gameAssembly, note))
            state->Log(GAKU_LOG_INFO, "[GakuAutoTools] IL2CPP UI probe ready");
        else
            state->Log(GAKU_LOG_WARNING, "[GakuAutoTools] IL2CPP UI probe partial/unavailable: " + note);
    }

    void OnTick(void* pluginState, float /*deltaTime*/)
    {
        auto* state = static_cast<PluginState*>(pluginState);
        if (!state) return;

        state->virtualInput.SetUnityThreadId(GetCurrentThreadId());
        state->windowGuard.OnMainThreadTick();
        state->ticks.fetch_add(1, std::memory_order_relaxed);

        if (!state->runtimeNotified.load(std::memory_order_acquire) && state->runtime.getGameAssembly)
        {
            if (void* ga = state->runtime.getGameAssembly())
            {
                state->runtimeNotified.store(true, std::memory_order_release);
                std::string note;
                state->uiProbe.Initialize(ga, note);
            }
        }
    }

    void OnActorTick(void* pluginState, void* activeActor, float /*deltaTime*/)
    {
        auto* state = static_cast<PluginState*>(pluginState);
        if (!state || !activeActor) return;
        state->actorTicks.fetch_add(1, std::memory_order_relaxed);
    }

    void DesktopUi(void* pluginState)
    {
        auto* state = static_cast<PluginState*>(pluginState);
        if (!state || state->shuttingDown.load(std::memory_order_acquire) || !state->hasDesktopUi)
            return;

        const WindowGuardSnapshot wsnap = state->windowGuard.Snapshot();
        const AudioMuteSnapshot asnap = state->audioMute.Snapshot();

        uint32_t activeLanguage = GAKU_LANGUAGE_ENGLISH;
        if (state->hasLanguage && state->language.getLanguage)
        {
            GakuUiLanguageV1 lang{};
            if (state->language.getLanguage(sizeof(lang), &lang) == GAKU_OK &&
                lang.abiVersion == GAKU_LANGUAGE_VERSION &&
                lang.structSize >= sizeof(lang))
            {
                activeLanguage = lang.language;
            }
        }

        DesktopUiPanelModel model{};
        model.version = kPluginVersion;
        model.language = activeLanguage;
        model.port = state->httpServer.BoundPort();
        model.httpOnline = (model.port != 0);
        model.tokenAuthEnabled = !state->config.token.empty();
        model.runtimeReady = state->uiProbe.IsReady();
        model.windowFound = state->virtualInput.GetClientSize(model.clientWidth, model.clientHeight);
        model.virtualInputHooks = state->virtualInput.HooksInstalled();
        model.inputGuard = state->virtualInput.IsInputGuardEnabled();
        model.windowGuardHooks = wsnap.hooksInstalled;
        model.keepBottom = wsnap.keepBottom;
        model.audioMuted = asnap.muted;
        model.taskbarEnsureCount = wsnap.taskbarEnsureCount;
        model.blockedFocusSteals = wsnap.blockedFocusSteals;
        model.frameProviderOwner = state->toolRegistry.FrameProviderOwner();
        model.frameProviderRegistered = !model.frameProviderOwner.empty();
        model.presentHookInstalled = state->presentCapture.IsHookInstalled();
        model.registeredTools = static_cast<uint32_t>(state->toolRegistry.ToolCount());
        model.telemetry = state->telemetry.Snapshot();

        DesktopUiPanelActions actions{};
        RenderDesktopUiPanel(
            state->desktopUi,
            state->hasAppearance ? &state->appearance : nullptr,
            model,
            actions);

        if (actions.toggleInputGuard)
            state->virtualInput.SetInputGuard(!model.inputGuard);
        if (actions.toggleKeepBottom)
            state->windowGuard.SetKeepBottomAsync(!model.keepBottom);
        if (actions.toggleMute)
            state->audioMute.SetMuted(!model.audioMuted);
    }

    void Shutdown(void* pluginState)
    {
        auto* state = static_cast<PluginState*>(pluginState);
        if (!state) return;

        state->shuttingDown.store(true, std::memory_order_release);
        state->toolRegistry.BeginShutdown();
        state->presentCapture.BeginShutdown();
        state->httpServer.Stop();
        state->presentCapture.Shutdown();
        state->virtualInput.Shutdown();
        state->windowGuard.Shutdown();
        state->audioMute.Shutdown();
        state->Log(GAKU_LOG_INFO, "[GakuAutoTools] Shut down cleanly.");
        delete state;
    }
}

extern "C" GAKU_PLUGIN_EXPORT GakuStatus GakuPlugin_Query(
    uint32_t requestedAbi, uint32_t outputSize, GakuPluginDescriptor* output)
{
    if (requestedAbi != GAKU_ABI_VERSION) return GAKU_E_VERSION;
    if (!output) return GAKU_E_INVALID_ARGUMENT;
    if (outputSize < sizeof(GakuPluginDescriptor)) return GAKU_E_SIZE;

    GakuPluginDescriptor descriptor{};
    descriptor.abiVersion = GAKU_ABI_VERSION;
    descriptor.structSize = sizeof(GakuPluginDescriptor);
    descriptor.id = "gaku.autotools";
    descriptor.name = "GakuAutoTools";
    descriptor.version = GakuAutoTools::kPluginVersion;
    descriptor.activate = Activate;
    descriptor.onRuntimeReady = OnRuntimeReady;
    descriptor.onTick = OnTick;
    descriptor.onActorTick = OnActorTick;
    descriptor.onDesktopUi = DesktopUi;
    descriptor.shutdown = Shutdown;
    *output = descriptor;
    return GAKU_OK;
}

extern "C" GAKU_PLUGIN_EXPORT GakuStatus GakuPlugin_QueryMetadata(
    uint32_t requestedAbi, uint32_t outputSize, GakuPluginMetadataV1* output)
{
    if (requestedAbi != GAKU_METADATA_ABI_VERSION) return GAKU_E_VERSION;
    if (!output) return GAKU_E_INVALID_ARGUMENT;
    if (outputSize < GAKU_METADATA_V1_BASE_SIZE) return GAKU_E_SIZE;

    static const GakuPluginLocalizedTextV1 kLocalizedSummaries[] = {
        {"en", "Read-only UI probe, virtual input, and HTTP/MCP automation bridge for GakuLoader."},
        {"zh-Hans", "适用于 GakuLoader 的只读 UI 探测、虚拟输入与 HTTP/MCP 自动化桥接插件。"},
        {"zh-Hant", "適用於 GakuLoader 的唯讀 UI 探測、虛擬輸入與 HTTP/MCP 自動化橋接外掛。"},
        {"ja", "GakuLoader 向けの読み取り専用 UI プローブ、仮想入力、HTTP/MCP 自動化ブリッジプラグイン。"},
    };

    const uint32_t negotiatedSize = (outputSize >= sizeof(GakuPluginMetadataV1))
        ? static_cast<uint32_t>(sizeof(GakuPluginMetadataV1))
        : static_cast<uint32_t>(GAKU_METADATA_V1_BASE_SIZE);
    GakuPluginMetadataV1 metadata{};
    metadata.abiVersion = GAKU_METADATA_ABI_VERSION;
    metadata.structSize = negotiatedSize;
    metadata.originalAuthor = "crested-ezios";
    metadata.maintainerCount = 0u;
    metadata.maintainers = nullptr;
    metadata.subVersion = "";
    metadata.releaseChannel = "stable";
    metadata.summary = "Read-only UI probe, virtual input, and HTTP/MCP automation bridge for GakuLoader.";
    metadata.localizedSummaryCount = static_cast<uint32_t>(std::size(kLocalizedSummaries));
    metadata.localizedSummaries = kLocalizedSummaries;
    metadata.repositoryUrl = "https://github.com/crested-ezios/GakuAutoTools";
    metadata.releaseUrl = "https://github.com/crested-ezios/GakuAutoTools/releases";
    metadata.issuesUrl = "https://github.com/crested-ezios/GakuAutoTools/issues";
    metadata.license = "MIT";
    metadata.minLoaderVersion = "1.1.0";
    metadata.dependencyCount = 0u;
    metadata.dependencies = nullptr;
    metadata.auxiliaryDllCount = 0u;
    metadata.auxiliaryDlls = nullptr;
    std::memcpy(output, &metadata, negotiatedSize);
    return GAKU_OK;
}

// Test helper exports? Keep DLL surface clean: test suite tests GakuAutoTools.dll
// via GakuPlugin_Query + GakuAutoToolsRegistryV1 + HTTP, and unit-tests headers directly.
