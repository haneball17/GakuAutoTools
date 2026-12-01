// SPDX-License-Identifier: MIT
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../include/GakuPlugin.h"
#include "../deps/imgui/imgui.h"
#include "AgentTelemetry.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace GakuAutoTools
{
    inline constexpr const char* kPluginVersion = "0.2.0-candidate";

    struct DesktopUiPanelModel
    {
        const char* version{kPluginVersion};
        bool httpOnline{false};
        uint16_t port{17170};
        bool tokenAuthEnabled{false};
        bool runtimeReady{false};
        bool windowFound{false};
        int clientWidth{0};
        int clientHeight{0};
        bool virtualInputHooks{false};
        bool inputGuard{false};
        bool windowGuardHooks{false};
        bool keepBottom{false};
        bool audioMuted{false};
        uint64_t taskbarEnsureCount{0};
        uint64_t blockedFocusSteals{0};
        bool frameProviderRegistered{false};
        std::string frameProviderOwner;
        bool presentHookInstalled{false};
        uint32_t registeredTools{0};
        AgentTelemetrySnapshot telemetry;
    };

    struct DesktopUiPanelActions
    {
        bool toggleInputGuard{false};
        bool toggleKeepBottom{false};
        bool toggleMute{false};
        bool sendToBottom{false};
        bool refreshTaskbar{false};
        bool clearTelemetry{false};
    };

    /**
     * Render the GakuAutoTools SVG icon geometry directly on an ImDrawList (viewBox 0 0 128 128).
     */
    inline void DrawAutoToolsIcon(ImDrawList* dl, ImVec2 origin, float size, ImU32 color)
    {
        if (!dl || size <= 4.0f) return;
        const float s = size / 128.0f;
        const float stroke = (std::max)(1.4f, 8.0f * s);
        auto pt = [origin, s](float x, float y) -> ImVec2 {
            return ImVec2(origin.x + x * s, origin.y + y * s);
        };

        // Square frame: M12 12 H116 V116 H12 Z
        dl->AddRect(pt(12.0f, 12.0f), pt(116.0f, 116.0f), color, 0.0f, 0, stroke);

        // Geometric 'G': M66 34 H48 L32 50 V78 L48 94 H80 L96 78 V64 H65
        const ImVec2 gPts[9] = {
            pt(66.0f, 34.0f),
            pt(48.0f, 34.0f),
            pt(32.0f, 50.0f),
            pt(32.0f, 78.0f),
            pt(48.0f, 94.0f),
            pt(80.0f, 94.0f),
            pt(96.0f, 78.0f),
            pt(96.0f, 64.0f),
            pt(65.0f, 64.0f),
        };
        dl->AddPolyline(gPts, 9, color, ImDrawFlags_None, stroke);

        // Center dot: cx=65, cy=64, r=7
        dl->AddCircleFilled(pt(65.0f, 64.0f), (std::max)(1.5f, 7.0f * s), color, 20);

        // 4-point sparkle centered at (91, 40):
        // M91 23 Q94 37 107 40 Q94 43 91 57 Q88 43 75 40 Q88 37 91 23 Z
        const ImVec2 c = pt(91.0f, 40.0f);
        auto quadPt = [&pt](ImVec2 p0, ImVec2 ctrl, ImVec2 p2, float t) -> ImVec2 {
            const float u = 1.0f - t;
            return ImVec2(
                u * u * p0.x + 2.0f * u * t * ctrl.x + t * t * p2.x,
                u * u * p0.y + 2.0f * u * t * ctrl.y + t * t * p2.y);
        };
        const ImVec2 arcs[4][3] = {
            {pt(91.0f, 23.0f), pt(94.0f, 37.0f), pt(107.0f, 40.0f)},
            {pt(107.0f, 40.0f), pt(94.0f, 43.0f), pt(91.0f, 57.0f)},
            {pt(91.0f, 57.0f), pt(88.0f, 43.0f), pt(75.0f, 40.0f)},
            {pt(75.0f, 40.0f), pt(88.0f, 37.0f), pt(91.0f, 23.0f)},
        };
        constexpr int kSteps = 5;
        for (int q = 0; q < 4; ++q)
        {
            ImVec2 prev = arcs[q][0];
            for (int step = 1; step <= kSteps; ++step)
            {
                const float t = static_cast<float>(step) / static_cast<float>(kSteps);
                const ImVec2 cur = quadPt(arcs[q][0], arcs[q][1], arcs[q][2], t);
                dl->AddTriangleFilled(c, prev, cur, color);
                prev = cur;
            }
        }
    }

    inline std::string FormatRequestLabel(const AgentRequestEntry& e)
    {
        if (!e.toolName.empty())
            return e.method + " " + e.path + " (" + e.toolName + ")";
        return e.method + " " + e.path;
    }

    inline std::string FormatActivitySummary(const AgentTelemetrySnapshot& t, uint64_t nowTickMs)
    {
        if (t.inFlight > 0)
            return "ACTIVE (" + std::to_string(t.inFlight) + " request running)";
        if (!t.hasLastRequest)
            return "IDLE (Waiting for agent)";
        const uint64_t ageMs = (nowTickMs >= t.lastRequestTickMs) ? (nowTickMs - t.lastRequestTickMs) : 0;
        const uint64_t ageSec = ageMs / 1000ULL;
        if (ageSec < 10ULL)
            return "ACTIVE (" + std::to_string(ageSec) + "s ago)";
        if (ageSec < 60ULL)
            return "IDLE (" + std::to_string(ageSec) + "s ago)";
        const uint64_t ageMin = ageSec / 60ULL;
        return "IDLE (" + std::to_string(ageMin) + "m ago)";
    }

    /**
     * Render the GakuAutoTools status dashboard inside GakuLoader's F1 Desktop UI panel.
     * Reports requested user actions via outActions.
     */
    inline void RenderDesktopUiPanel(const GakuDesktopUiService& desktopUi,
                                     const GakuAppearanceService* appearance,
                                     const DesktopUiPanelModel& model,
                                     DesktopUiPanelActions& outActions)
    {
        outActions = {};
        if (!desktopUi.bind) return;

        const GakuImGuiAbi abi{
            IMGUI_VERSION_NUM,
            sizeof(ImGuiIO),
            sizeof(ImGuiStyle),
            sizeof(ImDrawVert),
            sizeof(ImDrawIdx),
            sizeof(ImWchar)
        };
        GakuDesktopUiBinding binding{};
        if (desktopUi.bind(&abi, sizeof(binding), &binding) != GAKU_OK ||
            !binding.imguiContext || !binding.alloc || !binding.free)
        {
            return;
        }

        ImGui::SetAllocatorFunctions(binding.alloc, binding.free, binding.allocatorUserData);
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(binding.imguiContext));
        struct RestoreContext
        {
            ImGuiContext* ctx;
            ~RestoreContext() { ImGui::SetCurrentContext(ctx); }
        } restore{prevCtx};

        bool isLightTheme = false;
        if (appearance && appearance->getAppearance)
        {
            GakuUiAppearanceV1 app{};
            if (appearance->getAppearance(sizeof(app), &app) == GAKU_OK)
            {
                isLightTheme = (app.theme == GAKU_UI_THEME_PAPER_AND_INK ||
                                app.theme == GAKU_UI_THEME_APPLE_LIGHT);
            }
        }

        const ImU32 iconColor = isLightTheme
            ? IM_COL32(0x51, 0x3B, 0xDF, 255)
            : IM_COL32(0xFF, 0xFF, 0xFF, 255);
        const ImVec4 brandAccent = isLightTheme
            ? ImVec4(0.318f, 0.231f, 0.875f, 1.0f)
            : ImVec4(0.635f, 0.569f, 1.0f, 1.0f);
        const ImVec4 okGreen = isLightTheme
            ? ImVec4(0.08f, 0.52f, 0.24f, 1.0f)
            : ImVec4(0.29f, 0.87f, 0.50f, 1.0f);
        const ImVec4 warnAmber = isLightTheme
            ? ImVec4(0.75f, 0.42f, 0.02f, 1.0f)
            : ImVec4(0.98f, 0.75f, 0.14f, 1.0f);
        const ImVec4 errRed = isLightTheme
            ? ImVec4(0.76f, 0.14f, 0.14f, 1.0f)
            : ImVec4(0.97f, 0.44f, 0.44f, 1.0f);
        const ImVec4 mutedText = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);

        // Header with SVG-matched vector icon + version badge
        const float iconSize = (std::max)(36.0f, ImGui::GetTextLineHeight() * 2.5f);
        ImGui::Dummy(ImVec2(iconSize, iconSize));
        DrawAutoToolsIcon(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), iconSize, iconColor);

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted("GakuAutoTools");
        ImGui::SameLine();
        ImGui::TextColored(brandAccent, "v%s", model.version ? model.version : kPluginVersion);
        ImGui::SameLine();
        ImGui::TextColored(mutedText, "· GakuLoader ABI v%u", GAKU_ABI_VERSION);
        ImGui::TextColored(mutedText, "In-process virtual input, UI probe & HTTP/MCP bridge");
        ImGui::EndGroup();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // HTTP Server & Agent Activity
        const uint64_t nowMs = GetTickCount64();
        const bool agentHot = model.telemetry.inFlight > 0 ||
            (model.telemetry.hasLastRequest && nowMs >= model.telemetry.lastRequestTickMs &&
             (nowMs - model.telemetry.lastRequestTickMs) < 10000ULL);
        const std::string actText = FormatActivitySummary(model.telemetry, nowMs);

        ImGui::TextUnformatted("HTTP Server:");
        ImGui::SameLine();
        if (model.httpOnline)
            ImGui::TextColored(okGreen, "ONLINE  127.0.0.1:%u", static_cast<unsigned>(model.port));
        else
            ImGui::TextColored(errRed, "OFFLINE");
        ImGui::SameLine();
        ImGui::TextColored(mutedText, "(Auth: %s)", model.tokenAuthEnabled ? "X-Gaku-Token" : "Open loopback");

        ImGui::TextUnformatted("Agent State:");
        ImGui::SameLine();
        ImGui::TextColored(agentHot ? okGreen : (model.telemetry.hasLastRequest ? warnAmber : mutedText),
                           "%s", actText.c_str());
        ImGui::SameLine();
        ImGui::TextColored(mutedText, "· Total: %llu  Errors: %llu",
                           static_cast<unsigned long long>(model.telemetry.totalRequests),
                           static_cast<unsigned long long>(model.telemetry.failedRequests));

        if (model.telemetry.hasLastRequest)
        {
            const auto& last = model.telemetry.lastRequest;
            const std::string label = FormatRequestLabel(last);
            ImGui::TextUnformatted("Last Request:");
            ImGui::SameLine();
            ImGui::TextColored(last.httpStatus >= 400 ? errRed : ImGui::GetStyleColorVec4(ImGuiCol_Text),
                               "[%s] %s -> %d (%ums)",
                               last.timeLabel.c_str(),
                               label.c_str(),
                               last.httpStatus,
                               static_cast<unsigned>(last.elapsedMs));
        }
        else
        {
            ImGui::TextColored(mutedText, "Last Request: (none)");
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Subsystems & quick controls
        ImGui::Text("Window: %s (%dx%d)  |  UI Probe: %s  |  Hooks: %s  |  Tools: %u",
                    model.windowFound ? "Found" : "Pending",
                    model.clientWidth,
                    model.clientHeight,
                    model.runtimeReady ? "Ready" : "Waiting",
                    model.virtualInputHooks ? "Active" : "Disabled",
                    static_cast<unsigned>(model.registeredTools));

        if (model.frameProviderRegistered)
            ImGui::Text("Frame Source: Delegated (%s)", model.frameProviderOwner.c_str());
        else
            ImGui::Text("Frame Source: Lazy D3D12 Present (%s)",
                        model.presentHookInstalled ? "Hook Installed" : "Standby");

        ImGui::Text("Window Guard: %s (Hooks: %s, Taskbar fixes: %llu, Blocked steals: %llu)  |  Audio: %s",
                    model.keepBottom ? "Keep Bottom" : "Normal",
                    model.windowGuardHooks ? "Active" : "Partial",
                    static_cast<unsigned long long>(model.taskbarEnsureCount),
                    static_cast<unsigned long long>(model.blockedFocusSteals),
                    model.audioMuted ? "Muted" : "Audible");

        ImGui::Spacing();
        bool guard = model.inputGuard;
        if (ImGui::Checkbox("Input Guard (suppress physical mouse LMB on Unity thread)", &guard))
            outActions.toggleInputGuard = true;

        bool keepBot = model.keepBottom;
        if (ImGui::Checkbox("Keep Bottom (No-Focus Z-Order for Game/Console/Panel)", &keepBot))
            outActions.toggleKeepBottom = true;

        ImGui::SameLine();
        bool muted = model.audioMuted;
        if (ImGui::Checkbox("Mute Audio (WASAPI)", &muted))
            outActions.toggleMute = true;

        if (ImGui::Button("Send All to Bottom"))
            outActions.sendToBottom = true;
        ImGui::SameLine();
        if (ImGui::Button("Refresh Taskbar"))
            outActions.refreshTaskbar = true;
        ImGui::SameLine();
        ImGui::BeginDisabled(model.telemetry.recent.empty());
        if (ImGui::Button("Clear Recent"))
            outActions.clearTelemetry = true;
        ImGui::EndDisabled();

        if (!model.telemetry.recent.empty())
        {
            ImGui::Spacing();
            ImGui::TextUnformatted("Recent Agent Requests");
            const ImGuiTableFlags tFlags =
                ImGuiTableFlags_BordersInnerH |
                ImGuiTableFlags_RowBg |
                ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("##GakuAutoToolsRecentRequests", 4, tFlags, ImVec2(0.0f, 0.0f)))
            {
                ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 70.0f);
                ImGui::TableSetupColumn("Endpoint / Tool", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 56.0f);
                ImGui::TableSetupColumn("Latency", ImGuiTableColumnFlags_WidthFixed, 68.0f);
                ImGui::TableHeadersRow();

                for (auto it = model.telemetry.recent.rbegin(); it != model.telemetry.recent.rend(); ++it)
                {
                    const auto& row = *it;
                    const std::string lbl = FormatRequestLabel(row);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(mutedText, "%s", row.timeLabel.c_str());
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(lbl.c_str());
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextColored(row.httpStatus >= 400 ? errRed : okGreen, "%d", row.httpStatus);
                    ImGui::TableSetColumnIndex(3);
                    ImGui::Text("%ums", static_cast<unsigned>(row.elapsedMs));
                }
                ImGui::EndTable();
            }
        }
    }
}
