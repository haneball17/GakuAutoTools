// SPDX-License-Identifier: MIT
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propvarutil.h>
#include "../include/GakuPlugin.h"

#include <atomic>
#include <cstdint>
#include <cwchar>
#include <string>
#include <thread>

namespace GakuAutoTools
{
    struct WindowGuardSnapshot
    {
        bool hooksInstalled{false};
        bool keepBottom{false};
        bool unityMinimized{false};
        HWND unityHwnd{nullptr};
        HWND panelHwnd{nullptr};
        HWND consoleHwnd{nullptr};
        uint64_t styleEnsureCount{0};
        uint64_t taskbarEnsureCount{0};
        uint64_t blockedFocusSteals{0};
        uint64_t bottomPushCount{0};
    };

    /**
     * Keeps the Unity main window reliably registered on the Windows Taskbar
     * (fixing multi-window startup/grouping/shell-race disappearance) and
     * optionally keeps all process top-level windows (Unity main window,
     * dedicated debug console, and GakuLoader F1 panel) at HWND_BOTTOM without
     * stealing foreground focus from active user applications.
     */
    class WindowGuard
    {
    public:
        static constexpr wchar_t kUnityWindowClass[] = L"UnityWndClass";
        static constexpr wchar_t kPanelWindowClass[] = L"GakuModLoader.DesktopControl";
        static constexpr wchar_t kUnityAppId[] = L"Gakumas.Game";
        static constexpr wchar_t kPanelAppId[] = L"Gakumas.GakuLoader.Panel";
        static constexpr wchar_t kConsoleAppId[] = L"Gakumas.GakuLoader.Console";

        WindowGuard() = default;
        ~WindowGuard() { Shutdown(); }

        WindowGuard(const WindowGuard&) = delete;
        WindowGuard& operator=(const WindowGuard&) = delete;

        bool Initialize(const GakuHookService* hooks,
                        bool keepBottomOnStartup,
                        std::string& outError)
        {
            outError.clear();
            if (initialized_.exchange(true, std::memory_order_acq_rel))
                return true;

            if (hooks)
                hooks_ = *hooks;
            else
                hooks_ = {};

            keepBottom_.store(keepBottomOnStartup, std::memory_order_release);
            shuttingDown_.store(false, std::memory_order_release);
            s_instance_.store(this, std::memory_order_release);

            if (hooks_.acquireBatch && hooks_.release && hooks_.context)
            {
                HMODULE user32 = GetModuleHandleW(L"user32.dll");
                if (!user32) user32 = LoadLibraryW(L"user32.dll");
                if (user32)
                {
                    void* pShowWindow = reinterpret_cast<void*>(GetProcAddress(user32, "ShowWindow"));
                    void* pShowWindowAsync = reinterpret_cast<void*>(GetProcAddress(user32, "ShowWindowAsync"));
                    void* pSetWindowPos = reinterpret_cast<void*>(GetProcAddress(user32, "SetWindowPos"));
                    void* pSetForeground = reinterpret_cast<void*>(GetProcAddress(user32, "SetForegroundWindow"));
                    void* pBringTop = reinterpret_cast<void*>(GetProcAddress(user32, "BringWindowToTop"));
                    void* pSetActive = reinterpret_cast<void*>(GetProcAddress(user32, "SetActiveWindow"));

                    if (pShowWindow && pShowWindowAsync && pSetWindowPos && pSetForeground && pBringTop && pSetActive)
                    {
                        const GakuHookRequest reqs[6] = {
                            {pShowWindow, reinterpret_cast<void*>(&DetourShowWindow), reinterpret_cast<void**>(&s_origShowWindow_)},
                            {pShowWindowAsync, reinterpret_cast<void*>(&DetourShowWindowAsync), reinterpret_cast<void**>(&s_origShowWindowAsync_)},
                            {pSetWindowPos, reinterpret_cast<void*>(&DetourSetWindowPos), reinterpret_cast<void**>(&s_origSetWindowPos_)},
                            {pSetForeground, reinterpret_cast<void*>(&DetourSetForegroundWindow), reinterpret_cast<void**>(&s_origSetForegroundWindow_)},
                            {pBringTop, reinterpret_cast<void*>(&DetourBringWindowToTop), reinterpret_cast<void**>(&s_origBringWindowToTop_)},
                            {pSetActive, reinterpret_cast<void*>(&DetourSetActiveWindow), reinterpret_cast<void**>(&s_origSetActiveWindow_)},
                        };
                        const GakuStatus st = hooks_.acquireBatch(hooks_.context, 6, reqs);
                        if (st == GAKU_OK && s_origShowWindow_ && s_origShowWindowAsync_ &&
                            s_origSetWindowPos_ && s_origSetForegroundWindow_ &&
                            s_origBringWindowToTop_ && s_origSetActiveWindow_)
                        {
                            targetShowWindow_ = pShowWindow;
                            targetShowWindowAsync_ = pShowWindowAsync;
                            targetSetWindowPos_ = pSetWindowPos;
                            targetSetForeground_ = pSetForeground;
                            targetBringTop_ = pBringTop;
                            targetSetActive_ = pSetActive;
                            hooksInstalled_ = true;
                        }
                        else
                        {
                            ClearHookPointers();
                            outError = "window hooks acquireBatch failed with status=" + std::to_string(st);
                        }
                    }
                }
            }

            if (keepBottomOnStartup)
            {
                SendAllToBottom(true);
            }

            workerThread_ = std::thread([this]() { WorkerLoop(); });
            return true;
        }

        void Shutdown()
        {
            if (!initialized_.exchange(false, std::memory_order_acq_rel))
                return;

            shuttingDown_.store(true, std::memory_order_release);
            const HWND listener = listenerHwnd_.exchange(nullptr, std::memory_order_acq_rel);
            if (listener && IsWindow(listener))
                PostMessageW(listener, WM_CLOSE, 0, 0);

            if (workerThread_.joinable())
                workerThread_.join();

            if (hooksInstalled_ && hooks_.release && hooks_.context)
            {
                if (targetSetActive_) hooks_.release(hooks_.context, targetSetActive_);
                if (targetBringTop_) hooks_.release(hooks_.context, targetBringTop_);
                if (targetSetForeground_) hooks_.release(hooks_.context, targetSetForeground_);
                if (targetSetWindowPos_) hooks_.release(hooks_.context, targetSetWindowPos_);
                if (targetShowWindowAsync_) hooks_.release(hooks_.context, targetShowWindowAsync_);
                if (targetShowWindow_) hooks_.release(hooks_.context, targetShowWindow_);
            }
            hooksInstalled_ = false;
            ClearHookPointers();

            if (s_instance_.load(std::memory_order_acquire) == this)
                s_instance_.store(nullptr, std::memory_order_release);
        }

        void SetTestWindows(HWND unityHwnd, HWND panelHwnd, HWND consoleHwnd) noexcept
        {
            testUnityHwnd_.store(unityHwnd, std::memory_order_release);
            testPanelHwnd_.store(panelHwnd, std::memory_order_release);
            testConsoleHwnd_.store(consoleHwnd, std::memory_order_release);
        }

        void SetKeepBottom(bool enabled)
        {
            const bool prev = keepBottom_.exchange(enabled, std::memory_order_acq_rel);
            if (enabled && !prev)
            {
                SendAllToBottom(true);
            }
        }

        void SetKeepBottomAsync(bool enabled) noexcept
        {
            const bool prev = keepBottom_.exchange(enabled, std::memory_order_acq_rel);
            if (enabled && !prev)
            {
                RequestSendAllToBottomAsync(true);
            }
        }

        bool IsKeepBottomEnabled() const noexcept
        {
            return keepBottom_.load(std::memory_order_acquire);
        }

        void OnMainThreadTick() noexcept
        {
            const HWND unity = FindUnityWindow();
            if (unity)
            {
                const HWND prev = lastSeenUnity_.load(std::memory_order_acquire);
                const bool visible = IsWindowVisible(unity) != FALSE;
                const bool prevVis = lastUnityVisible_.load(std::memory_order_acquire);
                if (unity != prev || (visible && !prevVis))
                {
                    forceShellRefresh_.store(true, std::memory_order_release);
                }
                if (keepBottom_.load(std::memory_order_acquire) && visible && !prevVis && !IsIconic(unity))
                {
                    PushSingleWindowToBottom(unity, false);
                    RequestSendAllToBottomAsync(true);
                }
            }
        }

        bool SendAllToBottom(bool yieldForegroundIfOwned = true) noexcept
        {
            GuardScope guard;
            bool touched = false;
            const HWND unity = FindUnityWindow();
            const HWND panel = FindPanelWindow();
            const HWND console = FindConsoleWindow();

            const HWND fg = GetForegroundWindow();
            const bool fgIsManaged = fg && (fg == unity || fg == panel || fg == console);

            if (unity) touched |= PushSingleWindowToBottom(unity, false);
            if (panel) touched |= PushSingleWindowToBottom(panel, false);
            if (console) touched |= PushSingleWindowToBottom(console, false);

            if (yieldForegroundIfOwned && fgIsManaged)
            {
                YieldForegroundAwayFrom(unity, panel, console);
            }
            return touched;
        }

        bool FocusManagedWindow(const std::string& target) noexcept
        {
            HWND targetHwnd = nullptr;
            if (target == "panel")
                targetHwnd = FindPanelWindow();
            else if (target == "console")
                targetHwnd = FindConsoleWindow();
            else
                targetHwnd = FindUnityWindow();

            if (!targetHwnd || !IsWindow(targetHwnd))
                return false;

            GuardScope guard;
            const int showCmd = IsIconic(targetHwnd) ? SW_RESTORE : SW_SHOW;
            RawShowWindow(targetHwnd, showCmd);
            RawSetWindowPos(targetHwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            RawSetForegroundWindow(targetHwnd);
            return true;
        }

        bool RequestTaskbarRefreshNow() noexcept
        {
            forceShellRefresh_.store(true, std::memory_order_release);
            // Apply safe AppUserModelID + WS_EX_APPWINDOW immediately on caller thread;
            // ITaskbarList::AddTab MUST run on the STA worker thread that owns taskbarList_.
            const bool styleOk = EnsureUnityWindowStyleAndAppId();
            const HWND listener = listenerHwnd_.load(std::memory_order_acquire);
            if (listener && IsWindow(listener))
            {
                PostMessageW(listener, kMsgRefreshTaskbar, 0, 0);
            }
            return styleOk;
        }

        void RequestTaskbarRefreshAsync() noexcept
        {
            forceShellRefresh_.store(true, std::memory_order_release);
            const HWND listener = listenerHwnd_.load(std::memory_order_acquire);
            if (listener && IsWindow(listener))
            {
                PostMessageW(listener, kMsgRefreshTaskbar, 0, 0);
            }
        }

        void RequestSendAllToBottomAsync(bool yieldForegroundIfOwned = true) noexcept
        {
            if (yieldForegroundIfOwned)
                pendingSendYieldForeground_.store(true, std::memory_order_release);
            pendingSendAllToBottom_.store(true, std::memory_order_release);
            const HWND listener = listenerHwnd_.load(std::memory_order_acquire);
            if (listener && IsWindow(listener))
            {
                PostMessageW(listener, kMsgSendAllToBottom, 0, 0);
            }
        }

        WindowGuardSnapshot Snapshot() const noexcept
        {
            WindowGuardSnapshot snap{};
            snap.hooksInstalled = hooksInstalled_;
            snap.keepBottom = keepBottom_.load(std::memory_order_acquire);
            snap.unityHwnd = FindUnityWindow();
            snap.unityMinimized = snap.unityHwnd && IsWindow(snap.unityHwnd) && (IsIconic(snap.unityHwnd) != FALSE);
            snap.panelHwnd = FindPanelWindow();
            snap.consoleHwnd = FindConsoleWindow();
            snap.styleEnsureCount = styleEnsureCount_.load(std::memory_order_relaxed);
            snap.taskbarEnsureCount = taskbarEnsureCount_.load(std::memory_order_relaxed);
            snap.blockedFocusSteals = blockedFocusSteals_.load(std::memory_order_relaxed);
            snap.bottomPushCount = bottomPushCount_.load(std::memory_order_relaxed);
            return snap;
        }

        HWND FindUnityWindow() const noexcept
        {
            if (HWND forced = testUnityHwnd_.load(std::memory_order_acquire))
            {
                if (IsWindow(forced)) return forced;
            }
            const DWORD selfPid = GetCurrentProcessId();
            HWND hwnd = FindWindowW(kUnityWindowClass, L"gakumas");
            if (hwnd && BelongsToProcess(hwnd, selfPid)) return hwnd;

            HWND candidate = nullptr;
            while ((candidate = FindWindowExW(nullptr, candidate, kUnityWindowClass, nullptr)) != nullptr)
            {
                if (BelongsToProcess(candidate, selfPid)) return candidate;
            }
            return nullptr;
        }

        HWND FindPanelWindow() const noexcept
        {
            if (HWND forced = testPanelHwnd_.load(std::memory_order_acquire))
            {
                if (IsWindow(forced)) return forced;
            }
            const DWORD selfPid = GetCurrentProcessId();
            HWND candidate = nullptr;
            while ((candidate = FindWindowExW(nullptr, candidate, kPanelWindowClass, nullptr)) != nullptr)
            {
                if (BelongsToProcess(candidate, selfPid)) return candidate;
            }
            return nullptr;
        }

        HWND FindConsoleWindow() const noexcept
        {
            if (HWND forced = testConsoleHwnd_.load(std::memory_order_acquire))
            {
                if (IsWindow(forced)) return forced;
            }
            HWND con = GetConsoleWindow();
            if (!con || !IsWindow(con)) return nullptr;
            return IsDedicatedConsole() ? con : nullptr;
        }

    private:
        enum class ManagedKind
        {
            None = 0,
            Unity,
            Panel,
            Console,
        };

        struct GuardScope
        {
            GuardScope() noexcept { ++t_inGuardDepth_; }
            ~GuardScope() noexcept { --t_inGuardDepth_; }
        };

        void ClearHookPointers() noexcept
        {
            targetShowWindow_ = nullptr;
            targetShowWindowAsync_ = nullptr;
            targetSetWindowPos_ = nullptr;
            targetSetForeground_ = nullptr;
            targetBringTop_ = nullptr;
            targetSetActive_ = nullptr;
            s_origShowWindow_ = nullptr;
            s_origShowWindowAsync_ = nullptr;
            s_origSetWindowPos_ = nullptr;
            s_origSetForegroundWindow_ = nullptr;
            s_origBringWindowToTop_ = nullptr;
            s_origSetActiveWindow_ = nullptr;
        }

        static bool BelongsToProcess(HWND hwnd, DWORD expectedPid) noexcept
        {
            if (!hwnd || !IsWindow(hwnd)) return false;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            return pid == expectedPid;
        }

        static bool IsDedicatedConsole() noexcept
        {
            DWORD pids[8]{};
            const DWORD count = GetConsoleProcessList(pids, static_cast<DWORD>(std::size(pids)));
            return count == 1 && pids[0] == GetCurrentProcessId();
        }

        ManagedKind ClassifyWindow(HWND hwnd) const noexcept
        {
            if (!hwnd || !IsWindow(hwnd)) return ManagedKind::None;
            // Never interfere with child windows (e.g., WebView2 host child HWNDs).
            if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0)
                return ManagedKind::None;

            if (hwnd == testUnityHwnd_.load(std::memory_order_acquire)) return ManagedKind::Unity;
            if (hwnd == testPanelHwnd_.load(std::memory_order_acquire)) return ManagedKind::Panel;
            if (hwnd == testConsoleHwnd_.load(std::memory_order_acquire)) return ManagedKind::Console;

            const DWORD selfPid = GetCurrentProcessId();
            wchar_t cls[128]{};
            if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) > 0)
            {
                if (_wcsicmp(cls, kUnityWindowClass) == 0 && BelongsToProcess(hwnd, selfPid))
                    return ManagedKind::Unity;
                if (_wcsicmp(cls, kPanelWindowClass) == 0 && BelongsToProcess(hwnd, selfPid))
                    return ManagedKind::Panel;
            }
            if (hwnd == GetConsoleWindow() && IsDedicatedConsole())
                return ManagedKind::Console;
            return ManagedKind::None;
        }

        bool ShouldAllowPanelInteractiveFocus(ManagedKind kind) const noexcept
        {
            // Allow F1 toggle to focus GakuLoader panel ONLY when user already focused Unity or the panel.
            if (kind != ManagedKind::Panel) return false;
            const HWND fg = GetForegroundWindow();
            if (!fg) return false;
            const ManagedKind fgKind = ClassifyWindow(fg);
            return fgKind == ManagedKind::Unity || fgKind == ManagedKind::Panel;
        }

        static bool IsOwnedByCurrentThread(HWND hwnd) noexcept
        {
            if (!hwnd || !IsWindow(hwnd)) return false;
            return GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId();
        }

        bool PushSingleWindowToBottom(HWND hwnd, bool yieldIfForeground) noexcept
        {
            if (!hwnd || !IsWindow(hwnd)) return false;
            GuardScope guard;

            if (IsIconic(hwnd))
            {
                // Keep non-minimized if Unity window needs capture, but never steal focus.
                if (ClassifyWindow(hwnd) == ManagedKind::Unity)
                {
                    if (IsOwnedByCurrentThread(hwnd))
                        RawShowWindow(hwnd, SW_SHOWNOACTIVATE);
                    else
                        RawShowWindowAsync(hwnd, SW_SHOWNOACTIVATE);
                }
            }
            const BOOL ok = SafeSetWindowPos(
                hwnd,
                HWND_BOTTOM,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (ok)
                bottomPushCount_.fetch_add(1, std::memory_order_relaxed);

            if (yieldIfForeground && GetForegroundWindow() == hwnd)
            {
                YieldForegroundAwayFrom(FindUnityWindow(), FindPanelWindow(), FindConsoleWindow());
            }
            return ok != FALSE;
        }

        void YieldForegroundAwayFrom(HWND unity, HWND panel, HWND console) noexcept
        {
            // Walk Z-order top-down for the first visible non-managed top-level window to hand focus back.
            HWND cur = GetTopWindow(nullptr);
            while (cur)
            {
                if (cur != unity && cur != panel && cur != console &&
                    IsWindowVisible(cur) && !IsIconic(cur))
                {
                    const LONG_PTR ex = GetWindowLongPtrW(cur, GWL_EXSTYLE);
                    const LONG_PTR style = GetWindowLongPtrW(cur, GWL_STYLE);
                    if ((ex & WS_EX_NOACTIVATE) == 0 && (style & WS_CHILD) == 0)
                    {
                        wchar_t cls[64]{};
                        if (GetClassNameW(cur, cls, static_cast<int>(std::size(cls))) > 0 &&
                            _wcsicmp(cls, L"Shell_TrayWnd") != 0 &&
                            _wcsicmp(cls, L"Progman") != 0 &&
                            _wcsicmp(cls, L"WorkerW") != 0)
                        {
                            RawSetForegroundWindow(cur);
                            return;
                        }
                    }
                }
                cur = GetWindow(cur, GW_HWNDNEXT);
            }
        }

        static BOOL RawShowWindow(HWND hwnd, int cmd) noexcept
        {
            return s_origShowWindow_ ? s_origShowWindow_(hwnd, cmd) : ::ShowWindow(hwnd, cmd);
        }

        static BOOL RawShowWindowAsync(HWND hwnd, int cmd) noexcept
        {
            return s_origShowWindowAsync_ ? s_origShowWindowAsync_(hwnd, cmd) : ::ShowWindowAsync(hwnd, cmd);
        }

        static BOOL RawSetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags) noexcept
        {
            return s_origSetWindowPos_
                ? s_origSetWindowPos_(hwnd, after, x, y, cx, cy, flags)
                : ::SetWindowPos(hwnd, after, x, y, cx, cy, flags);
        }

        static BOOL SafeSetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags) noexcept
        {
            if (!IsOwnedByCurrentThread(hwnd))
                flags |= SWP_ASYNCWINDOWPOS;
            return RawSetWindowPos(hwnd, after, x, y, cx, cy, flags);
        }

        static BOOL RawSetForegroundWindow(HWND hwnd) noexcept
        {
            return s_origSetForegroundWindow_ ? s_origSetForegroundWindow_(hwnd) : ::SetForegroundWindow(hwnd);
        }

        static BOOL WINAPI DetourShowWindow(HWND hwnd, int nCmdShow)
        {
            WindowGuard* self = s_instance_.load(std::memory_order_acquire);
            if (self && t_inGuardDepth_ == 0 && self->keepBottom_.load(std::memory_order_acquire))
            {
                const ManagedKind kind = self->ClassifyWindow(hwnd);
                if (kind != ManagedKind::None && !self->ShouldAllowPanelInteractiveFocus(kind))
                {
                    if (nCmdShow == SW_SHOW || nCmdShow == SW_SHOWNORMAL ||
                        nCmdShow == SW_SHOWMAXIMIZED || nCmdShow == SW_RESTORE ||
                        nCmdShow == SW_SHOWDEFAULT)
                    {
                        nCmdShow = SW_SHOWNOACTIVATE;
                        self->blockedFocusSteals_.fetch_add(1, std::memory_order_relaxed);
                    }
                    GuardScope guard;
                    const BOOL res = RawShowWindow(hwnd, nCmdShow);
                    SafeSetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    self->bottomPushCount_.fetch_add(1, std::memory_order_relaxed);
                    return res;
                }
            }
            return RawShowWindow(hwnd, nCmdShow);
        }

        static BOOL WINAPI DetourShowWindowAsync(HWND hwnd, int nCmdShow)
        {
            WindowGuard* self = s_instance_.load(std::memory_order_acquire);
            if (self && t_inGuardDepth_ == 0 && self->keepBottom_.load(std::memory_order_acquire))
            {
                const ManagedKind kind = self->ClassifyWindow(hwnd);
                if (kind != ManagedKind::None && !self->ShouldAllowPanelInteractiveFocus(kind))
                {
                    if (nCmdShow == SW_SHOW || nCmdShow == SW_SHOWNORMAL ||
                        nCmdShow == SW_SHOWMAXIMIZED || nCmdShow == SW_RESTORE ||
                        nCmdShow == SW_SHOWDEFAULT)
                    {
                        nCmdShow = SW_SHOWNOACTIVATE;
                        self->blockedFocusSteals_.fetch_add(1, std::memory_order_relaxed);
                    }
                    GuardScope guard;
                    const BOOL res = RawShowWindowAsync(hwnd, nCmdShow);
                    SafeSetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    return res;
                }
            }
            return RawShowWindowAsync(hwnd, nCmdShow);
        }

        static BOOL WINAPI DetourSetWindowPos(HWND hwnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags)
        {
            WindowGuard* self = s_instance_.load(std::memory_order_acquire);
            if (self && t_inGuardDepth_ == 0 && self->keepBottom_.load(std::memory_order_acquire))
            {
                const ManagedKind kind = self->ClassifyWindow(hwnd);
                if (kind != ManagedKind::None && !self->ShouldAllowPanelInteractiveFocus(kind))
                {
                    uFlags |= SWP_NOACTIVATE;
                    if ((uFlags & SWP_NOZORDER) == 0 && hWndInsertAfter != HWND_BOTTOM)
                    {
                        hWndInsertAfter = HWND_BOTTOM;
                        self->bottomPushCount_.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            return RawSetWindowPos(hwnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
        }

        static BOOL WINAPI DetourSetForegroundWindow(HWND hwnd)
        {
            WindowGuard* self = s_instance_.load(std::memory_order_acquire);
            if (self && t_inGuardDepth_ == 0 && self->keepBottom_.load(std::memory_order_acquire))
            {
                const ManagedKind kind = self->ClassifyWindow(hwnd);
                if (kind != ManagedKind::None && !self->ShouldAllowPanelInteractiveFocus(kind))
                {
                    self->blockedFocusSteals_.fetch_add(1, std::memory_order_relaxed);
                    GuardScope guard;
                    SafeSetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    return TRUE;
                }
            }
            return RawSetForegroundWindow(hwnd);
        }

        static BOOL WINAPI DetourBringWindowToTop(HWND hwnd)
        {
            WindowGuard* self = s_instance_.load(std::memory_order_acquire);
            if (self && t_inGuardDepth_ == 0 && self->keepBottom_.load(std::memory_order_acquire))
            {
                const ManagedKind kind = self->ClassifyWindow(hwnd);
                if (kind != ManagedKind::None && !self->ShouldAllowPanelInteractiveFocus(kind))
                {
                    self->blockedFocusSteals_.fetch_add(1, std::memory_order_relaxed);
                    GuardScope guard;
                    SafeSetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    return TRUE;
                }
            }
            return s_origBringWindowToTop_ ? s_origBringWindowToTop_(hwnd) : ::BringWindowToTop(hwnd);
        }

        static HWND WINAPI DetourSetActiveWindow(HWND hwnd)
        {
            WindowGuard* self = s_instance_.load(std::memory_order_acquire);
            if (self && t_inGuardDepth_ == 0 && self->keepBottom_.load(std::memory_order_acquire))
            {
                const ManagedKind kind = self->ClassifyWindow(hwnd);
                if (kind != ManagedKind::None && !self->ShouldAllowPanelInteractiveFocus(kind))
                {
                    self->blockedFocusSteals_.fetch_add(1, std::memory_order_relaxed);
                    return GetActiveWindow();
                }
            }
            return s_origSetActiveWindow_ ? s_origSetActiveWindow_(hwnd) : ::SetActiveWindow(hwnd);
        }

        void ApplyWindowAppUserModelId(HWND hwnd, const wchar_t* appId) noexcept
        {
            if (!hwnd || !IsWindow(hwnd) || !appId || !*appId) return;

            using ShGetPropStoreFn = HRESULT (WINAPI*)(HWND, REFIID, void**);
            static const ShGetPropStoreFn pShGetPropStore = []() -> ShGetPropStoreFn {
                HMODULE shell32 = GetModuleHandleW(L"shell32.dll");
                if (!shell32) shell32 = LoadLibraryW(L"shell32.dll");
                return shell32 ? reinterpret_cast<ShGetPropStoreFn>(
                    GetProcAddress(shell32, "SHGetPropertyStoreForWindow")) : nullptr;
            }();
            if (!pShGetPropStore) return;

            // PKEY_AppUserModel_ID: {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, pid=5
            static constexpr PROPERTYKEY kPkeyAppUserModelId{
                {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}},
                5
            };

            IPropertyStore* store = nullptr;
            if (FAILED(pShGetPropStore(hwnd, IID_PPV_ARGS(&store))) || !store)
                return;

            PROPVARIANT pv{};
            pv.vt = VT_LPWSTR;
            pv.pwszVal = const_cast<LPWSTR>(appId);
            store->SetValue(kPkeyAppUserModelId, pv);
            store->Commit();
            store->Release();
        }

        bool EnsureUnityWindowStyleAndAppId() noexcept
        {
            const HWND unity = FindUnityWindow();
            const HWND panel = FindPanelWindow();
            const HWND console = FindConsoleWindow();

            if (panel && panel != lastAppliedPanel_.load(std::memory_order_acquire))
            {
                ApplyWindowAppUserModelId(panel, kPanelAppId);
                lastAppliedPanel_.store(panel, std::memory_order_release);
            }
            if (console && console != lastAppliedConsole_.load(std::memory_order_acquire))
            {
                ApplyWindowAppUserModelId(console, kConsoleAppId);
                lastAppliedConsole_.store(console, std::memory_order_release);
            }

            if (!unity || !IsWindow(unity))
                return false;

            ApplyWindowAppUserModelId(unity, kUnityAppId);

            // Guarantee Unity top-level window carries WS_EX_APPWINDOW (and never WS_EX_TOOLWINDOW).
            if (GetWindow(unity, GW_OWNER) == nullptr)
            {
                const LONG_PTR ex = GetWindowLongPtrW(unity, GWL_EXSTYLE);
                const LONG_PTR desiredEx = (ex & ~static_cast<LONG_PTR>(WS_EX_TOOLWINDOW)) | static_cast<LONG_PTR>(WS_EX_APPWINDOW);
                if (desiredEx != ex)
                {
                    SetWindowLongPtrW(unity, GWL_EXSTYLE, desiredEx);
                    GuardScope guard;
                    SafeSetWindowPos(unity, nullptr, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
                }
            }
            styleEnsureCount_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }

        bool EnsureUnityTaskbarState(bool forceRefresh) noexcept
        {
            const HWND unity = FindUnityWindow();
            if (!unity || !IsWindow(unity))
            {
                EnsureUnityWindowStyleAndAppId();
                return false;
            }

            const bool visible = IsWindowVisible(unity) != FALSE;
            const HWND prevUnity = lastSeenUnity_.exchange(unity, std::memory_order_acq_rel);
            const bool prevVis = lastUnityVisible_.exchange(visible, std::memory_order_acq_rel);
            const bool changed = forceRefresh || (unity != prevUnity) || (visible && !prevVis);

            if (!changed && !forceShellRefresh_.load(std::memory_order_acquire))
                return false;

            EnsureUnityWindowStyleAndAppId();

            if (visible)
            {
                ITaskbarList* tbl = EnsureTaskbarList();
                if (tbl)
                {
                    if (SUCCEEDED(tbl->AddTab(unity)))
                        taskbarEnsureCount_.fetch_add(1, std::memory_order_relaxed);
                }
                forceShellRefresh_.store(false, std::memory_order_release);

                if (keepBottom_.load(std::memory_order_acquire) && (unity != prevUnity || !prevVis) && !IsIconic(unity))
                {
                    PushSingleWindowToBottom(unity, true);
                }
            }
            return true;
        }

        ITaskbarList* EnsureTaskbarList() noexcept
        {
            if (taskbarList_) return taskbarList_;
            if (!comReadyOnWorker_) return nullptr;
            ITaskbarList* tbl = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tbl))) && tbl)
            {
                if (SUCCEEDED(tbl->HrInit()))
                {
                    taskbarList_ = tbl;
                    return taskbarList_;
                }
                tbl->Release();
            }
            return nullptr;
        }

        static constexpr UINT kMsgRefreshTaskbar = WM_APP + 1;
        static constexpr UINT kMsgSendAllToBottom = WM_APP + 2;

        void FlushPendingAsyncSendToBottom() noexcept
        {
            if (pendingSendAllToBottom_.exchange(false, std::memory_order_acq_rel))
            {
                const bool yieldFg = pendingSendYieldForeground_.exchange(false, std::memory_order_acq_rel);
                SendAllToBottom(yieldFg);
            }
        }

        static LRESULT CALLBACK ListenerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            WindowGuard* self = reinterpret_cast<WindowGuard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (msg == WM_NCCREATE)
            {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
                self = reinterpret_cast<WindowGuard*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
                return TRUE;
            }
            if (self && msg == kMsgRefreshTaskbar)
            {
                self->forceShellRefresh_.store(true, std::memory_order_release);
                self->EnsureUnityTaskbarState(true);
                return 0;
            }
            if (self && msg == kMsgSendAllToBottom)
            {
                self->FlushPendingAsyncSendToBottom();
                return 0;
            }
            if (self && self->taskbarCreatedMsg_ != 0 && msg == self->taskbarCreatedMsg_)
            {
                self->forceShellRefresh_.store(true, std::memory_order_release);
                self->lastAppliedPanel_.store(nullptr, std::memory_order_release);
                self->lastAppliedConsole_.store(nullptr, std::memory_order_release);
                self->EnsureUnityTaskbarState(true);
                return 0;
            }
            if (msg == WM_CLOSE)
            {
                DestroyWindow(hwnd);
                return 0;
            }
            if (msg == WM_DESTROY)
            {
                PostQuitMessage(0);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        void WorkerLoop()
        {
            const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            comReadyOnWorker_ = SUCCEEDED(hrCom);

            taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

            const wchar_t* clsName = L"GakuAutoTools.WindowGuardListener";
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = ListenerWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = clsName;
            RegisterClassExW(&wc);

            HWND listener = CreateWindowExW(
                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                clsName,
                L"",
                WS_POPUP,
                0, 0, 0, 0,
                nullptr, nullptr, wc.hInstance, this);
            listenerHwnd_.store(listener, std::memory_order_release);

            EnsureUnityTaskbarState(true);
            FlushPendingAsyncSendToBottom();

            ULONGLONG lastCheckMs = GetTickCount64();
            while (!shuttingDown_.load(std::memory_order_acquire))
            {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    if (msg.message == WM_QUIT)
                    {
                        shuttingDown_.store(true, std::memory_order_release);
                        break;
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                if (shuttingDown_.load(std::memory_order_acquire))
                    break;

                FlushPendingAsyncSendToBottom();

                const ULONGLONG now = GetTickCount64();
                if (now - lastCheckMs >= 450ULL)
                {
                    lastCheckMs = now;
                    EnsureUnityTaskbarState(forceShellRefresh_.load(std::memory_order_acquire));
                    if (keepBottom_.load(std::memory_order_acquire))
                    {
                        const HWND panel = FindPanelWindow();
                        if (panel && panel != lastStartupPanelSunk_.load(std::memory_order_acquire) && IsWindowVisible(panel))
                        {
                            PushSingleWindowToBottom(panel, true);
                            lastStartupPanelSunk_.store(panel, std::memory_order_release);
                        }
                        const HWND console = FindConsoleWindow();
                        if (console && console != lastStartupConsoleSunk_.load(std::memory_order_acquire) && IsWindowVisible(console))
                        {
                            PushSingleWindowToBottom(console, true);
                            lastStartupConsoleSunk_.store(console, std::memory_order_release);
                        }
                    }
                }

                MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
            }

            if (taskbarList_)
            {
                taskbarList_->Release();
                taskbarList_ = nullptr;
            }
            if (listener && IsWindow(listener))
                DestroyWindow(listener);
            listenerHwnd_.store(nullptr, std::memory_order_release);

            if (comReadyOnWorker_)
            {
                CoUninitialize();
                comReadyOnWorker_ = false;
            }
        }

        using ShowWindowFn = BOOL(WINAPI*)(HWND, int);
        using ShowWindowAsyncFn = BOOL(WINAPI*)(HWND, int);
        using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
        using SetForegroundWindowFn = BOOL(WINAPI*)(HWND);
        using BringWindowToTopFn = BOOL(WINAPI*)(HWND);
        using SetActiveWindowFn = HWND(WINAPI*)(HWND);

        inline static std::atomic<WindowGuard*> s_instance_{nullptr};
        inline static thread_local int t_inGuardDepth_{0};
        inline static ShowWindowFn s_origShowWindow_{nullptr};
        inline static ShowWindowAsyncFn s_origShowWindowAsync_{nullptr};
        inline static SetWindowPosFn s_origSetWindowPos_{nullptr};
        inline static SetForegroundWindowFn s_origSetForegroundWindow_{nullptr};
        inline static BringWindowToTopFn s_origBringWindowToTop_{nullptr};
        inline static SetActiveWindowFn s_origSetActiveWindow_{nullptr};

        GakuHookService hooks_{};
        bool hooksInstalled_{false};
        void* targetShowWindow_{nullptr};
        void* targetShowWindowAsync_{nullptr};
        void* targetSetWindowPos_{nullptr};
        void* targetSetForeground_{nullptr};
        void* targetBringTop_{nullptr};
        void* targetSetActive_{nullptr};

        std::atomic<bool> initialized_{false};
        std::atomic<bool> shuttingDown_{false};
        std::atomic<bool> keepBottom_{false};
        std::atomic<bool> forceShellRefresh_{true};
        std::atomic<bool> pendingSendAllToBottom_{false};
        std::atomic<bool> pendingSendYieldForeground_{false};
        std::atomic<HWND> listenerHwnd_{nullptr};

        std::atomic<HWND> testUnityHwnd_{nullptr};
        std::atomic<HWND> testPanelHwnd_{nullptr};
        std::atomic<HWND> testConsoleHwnd_{nullptr};

        std::atomic<HWND> lastSeenUnity_{nullptr};
        std::atomic<bool> lastUnityVisible_{false};
        std::atomic<HWND> lastAppliedPanel_{nullptr};
        std::atomic<HWND> lastAppliedConsole_{nullptr};
        std::atomic<HWND> lastStartupPanelSunk_{nullptr};
        std::atomic<HWND> lastStartupConsoleSunk_{nullptr};

        std::atomic<uint64_t> styleEnsureCount_{0};
        std::atomic<uint64_t> taskbarEnsureCount_{0};
        std::atomic<uint64_t> blockedFocusSteals_{0};
        std::atomic<uint64_t> bottomPushCount_{0};

        UINT taskbarCreatedMsg_{0};
        bool comReadyOnWorker_{false};
        ITaskbarList* taskbarList_{nullptr};
        std::thread workerThread_;
    };
}
