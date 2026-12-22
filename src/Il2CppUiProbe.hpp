#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include "JsonWriter.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <vector>

namespace GakuAutoTools
{
    struct UiRect
    {
        int x{0};
        int y{0};
        int w{0};
        int h{0};
        int cx{0};
        int cy{0};
        bool valid{false};
    };

    struct UiTextEntry
    {
        std::string kind; // "tmp_text" | "ui_text"
        std::string text;
        std::string name;
        std::string path;
        UiRect rect;
    };

    struct UiButtonEntry
    {
        std::string kind; // "button" | "selectable"
        std::string name;
        std::string path;
        std::string label;
        bool interactable{true};
        UiRect rect;
    };

    struct ExamStateSnapshot
    {
        bool present{false};
        bool available{false};
        std::string sourceKind{"unavailable"}; // "runtime_model" | "unavailable"
        std::string examInstanceId;
        uint64_t stateSeq{0};
        int remainingTurns{-1};
        int hp{-1};
        int score{-1};
        bool stable{false};
        bool occluded{false};
        bool modalOpen{false};
        bool actionReflected{true};
        std::string reason;
    };

    struct UiSnapshot
    {
        bool runtimeReady{false};
        uint64_t snapshotSeq{0};
        uint64_t ticks{0};
        std::string activeScene;
        std::string topScreen;
        int screenWidth{0};
        int screenHeight{0};
        int clientWidth{0};
        int clientHeight{0};
        int nodesVisited{0};
        bool truncated{false};
        std::string error;
        ExamStateSnapshot examState;
        std::vector<UiTextEntry> texts;
        std::vector<UiButtonEntry> buttons;

        std::string ToJson(bool includeButtons) const
        {
            Json::Builder j;
            j.BeginObject();
            j.KvBool("ok", error.empty() && runtimeReady);
            j.KvBool("runtimeReady", runtimeReady);
            j.KvUInt("snapshotSeq", snapshotSeq);
            if (ticks > 0) j.KvUInt("ticks", ticks);
            j.KvString("activeScene", activeScene);
            j.KvString("topScreen", topScreen);
            j.KvInt("screenWidth", screenWidth);
            j.KvInt("screenHeight", screenHeight);
            j.KvInt("clientWidth", clientWidth);
            j.KvInt("clientHeight", clientHeight);
            j.KvInt("nodesVisited", nodesVisited);
            j.KvBool("truncated", truncated);
            if (!error.empty()) j.KvString("error", error);

            if (examState.present)
            {
                j.Key("examState");
                j.BeginObject();
                j.KvBool("available", examState.available);
                j.KvString("sourceKind", examState.sourceKind);
                if (!examState.examInstanceId.empty())
                    j.KvString("examInstanceId", examState.examInstanceId);
                j.KvUInt("stateSeq", examState.stateSeq);
                if (examState.remainingTurns >= 0)
                    j.KvInt("remainingTurns", examState.remainingTurns);
                if (examState.hp >= 0)
                    j.KvInt("hp", examState.hp);
                if (examState.score >= 0)
                    j.KvInt("score", examState.score);
                j.KvBool("stable", examState.stable);
                j.KvBool("occluded", examState.occluded);
                j.KvBool("modalOpen", examState.modalOpen);
                j.KvBool("actionReflected", examState.actionReflected);
                if (!examState.reason.empty())
                    j.KvString("reason", examState.reason);
                j.EndObject();
            }

            j.Key("texts");
            j.BeginArray();
            for (const auto& t : texts)
            {
                j.BeginObject();
                j.KvString("kind", t.kind);
                j.KvString("text", t.text);
                j.KvString("name", t.name);
                j.KvString("path", t.path);
                j.KvBool("hasRect", t.rect.valid);
                if (t.rect.valid)
                {
                    j.Key("rect");
                    j.BeginArray();
                    j.Int(t.rect.x);
                    j.Int(t.rect.y);
                    j.Int(t.rect.w);
                    j.Int(t.rect.h);
                    j.EndArray();
                    j.Key("center");
                    j.BeginArray();
                    j.Int(t.rect.cx);
                    j.Int(t.rect.cy);
                    j.EndArray();
                }
                j.EndObject();
            }
            j.EndArray();

            if (includeButtons)
            {
                j.Key("buttons");
                j.BeginArray();
                for (const auto& b : buttons)
                {
                    j.BeginObject();
                    j.KvString("kind", b.kind);
                    j.KvString("name", b.name);
                    j.KvString("path", b.path);
                    j.KvString("label", b.label);
                    j.KvBool("interactable", b.interactable);
                    j.KvBool("hasRect", b.rect.valid);
                    if (b.rect.valid)
                    {
                        j.Key("rect");
                        j.BeginArray();
                        j.Int(b.rect.x);
                        j.Int(b.rect.y);
                        j.Int(b.rect.w);
                        j.Int(b.rect.h);
                        j.EndArray();
                        j.Key("center");
                        j.BeginArray();
                        j.Int(b.rect.cx);
                        j.Int(b.rect.cy);
                        j.EndArray();
                    }
                    j.EndObject();
                }
                j.EndArray();
            }

            j.EndObject();
            return j.Take();
        }
    };

    namespace Il2CppSeh
    {
        struct Vec3
        {
            float x;
            float y;
            float z;
        };

        using FnDomainGet = void* (*)();
        using FnAssemblyOpen = void* (*)(void*, const char*);
        using FnAssemblyGetImage = void* (*)(void*);
        using FnClassFromName = void* (*)(void*, const char*, const char*);
        using FnClassGetMethods = const void* (*)(void*, void**);
        using FnClassGetMethodFromName = const void* (*)(void*, const char*, int);
        using FnMethodGetName = const char* (*)(const void*);
        using FnMethodGetParamCount = uint32_t (*)(const void*);
        using FnMethodGetParam = void* (*)(const void*, uint32_t);
        using FnMethodIsGeneric = bool (*)(const void*);
        using FnTypeGetType = int (*)(void*);
        using FnClassFromType = void* (*)(void*);
        using FnRuntimeInvoke = void* (*)(const void*, void*, void**, void**);
        using FnObjectUnbox = void* (*)(void*);
        using FnArrayNew = void* (*)(void*, uintptr_t);
        using FnArrayLength = int32_t (*)(void*);
        using FnArrayHeaderSize = int32_t (*)();
        using FnClassGetType = void* (*)(void*);
        using FnTypeGetObject = void* (*)(void*);
        using FnObjectGetClass = void* (*)(void*);
        using FnClassGetName = const char* (*)(void*);
        using FnStringNew = void* (*)(const char*);
        using FnClassGetField = void* (*)(void*, const char*);
        using FnClassGetFields = void* (*)(void*, void**);
        using FnFieldGetName = const char* (*)(void*);
        using FnFieldGetFlags = int (*)(void*);
        using FnFieldGetValueObject = void* (*)(void*, void*);
        using FnClassIsAssignableFrom = bool (*)(void*, void*);
        using FnClassGetParent = void* (*)(void*);
        using FnClassIsEnum = bool (*)(void*);
        using FnClassGetProperties = const void* (*)(void*, void**);
        using FnPropertyGetName = const char* (*)(const void*);
        using FnPropertyGetGetMethod = const void* (*)(const void*);

        inline void* SafeInvoke(FnRuntimeInvoke fn, const void* method, void* obj, void** args, bool* outExc) noexcept
        {
            if (outExc) *outExc = false;
            if (!fn || !method) return nullptr;
            __try
            {
                void* exc = nullptr;
                void* ret = fn(method, obj, args, &exc);
                if (exc)
                {
                    if (outExc) *outExc = true;
                    return nullptr;
                }
                return ret;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                if (outExc) *outExc = true;
                return nullptr;
            }
        }

        inline bool SafeUnboxInt(FnObjectUnbox fn, void* obj, int32_t& outVal) noexcept
        {
            if (!fn || !obj) return false;
            __try
            {
                void* raw = fn(obj);
                if (!raw) return false;
                outVal = *static_cast<const int32_t*>(raw);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline bool SafeUnboxBool(FnObjectUnbox fn, void* obj, bool& outVal) noexcept
        {
            if (!fn || !obj) return false;
            __try
            {
                void* raw = fn(obj);
                if (!raw) return false;
                outVal = (*static_cast<const uint8_t*>(raw)) != 0;
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline bool SafeUnboxFloat(FnObjectUnbox fn, void* obj, float& outVal) noexcept
        {
            if (!fn || !obj) return false;
            __try
            {
                void* raw = fn(obj);
                if (!raw) return false;
                outVal = *static_cast<const float*>(raw);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline bool SafeUnboxDouble(FnObjectUnbox fn, void* obj, double& outVal) noexcept
        {
            if (!fn || !obj) return false;
            __try
            {
                void* raw = fn(obj);
                if (!raw) return false;
                outVal = *static_cast<const double*>(raw);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline void* SafeReadField(FnFieldGetValueObject fn, void* field, void* obj) noexcept
        {
            if (!fn || !field || !obj) return nullptr;
            __try { return fn(field, obj); }
            __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
        }

        inline bool SafeUnboxVec3(FnObjectUnbox fn, void* obj, Vec3& outVal) noexcept
        {
            if (!fn || !obj) return false;
            __try
            {
                void* raw = fn(obj);
                if (!raw) return false;
                outVal = *static_cast<const Vec3*>(raw);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline void* SafeReadRefArraySlot(void* arr, int32_t hdrSize, int32_t index) noexcept
        {
            if (!arr || hdrSize <= 0 || index < 0) return nullptr;
            __try
            {
                const char* base = reinterpret_cast<const char*>(arr) + hdrSize;
                return *reinterpret_cast<void* const*>(base + static_cast<size_t>(index) * sizeof(void*));
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
        }

        inline bool SafeReadVec3Array(void* arr, int32_t hdrSize, int32_t count, Vec3* outVecs) noexcept
        {
            if (!arr || hdrSize <= 0 || count <= 0 || !outVecs) return false;
            __try
            {
                const char* base = reinterpret_cast<const char*>(arr) + hdrSize;
                const Vec3* src = reinterpret_cast<const Vec3*>(base);
                for (int32_t i = 0; i < count; ++i) outVecs[i] = src[i];
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline const char* SafeClassName(FnObjectGetClass getCls, FnClassGetName getName, void* obj) noexcept
        {
            if (!getCls || !getName || !obj) return nullptr;
            __try
            {
                void* k = getCls(obj);
                return k ? getName(k) : nullptr;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
        }

        inline int SafeReadIl2CppStringUtf8(void* strObj, char* outBuf, size_t capacity) noexcept
        {
            if (!outBuf || capacity == 0) return 0;
            outBuf[0] = '\0';
            if (!strObj) return 0;
            __try
            {
                const int32_t len = *reinterpret_cast<const int32_t*>(reinterpret_cast<const char*>(strObj) + 16);
                if (len <= 0) return 0;
                const int32_t clamped = (len > 4096) ? 4096 : len;
                const wchar_t* chars = reinterpret_cast<const wchar_t*>(reinterpret_cast<const char*>(strObj) + 20);
                int bytes = WideCharToMultiByte(CP_UTF8, 0, chars, clamped, outBuf, static_cast<int>(capacity - 1), nullptr, nullptr);
                if (bytes <= 0)
                {
                    outBuf[0] = '\0';
                    return 0;
                }
                outBuf[bytes] = '\0';
                return bytes;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                outBuf[0] = '\0';
                return 0;
            }
        }
    }

    class Il2CppUiProbe
    {
    public:
        bool Initialize(void* gameAssemblyHandle, std::string& outNote)
        {
            outNote.clear();
            if (initialized_.load(std::memory_order_acquire)) return true;

            HMODULE mod = static_cast<HMODULE>(gameAssemblyHandle);
            if (!mod) mod = GetModuleHandleW(L"GameAssembly.dll");
            if (!mod)
            {
                outNote = "GameAssembly.dll not loaded";
                return false;
            }

            auto res = [mod](const char* name, auto& dst) -> bool {
                dst = reinterpret_cast<std::decay_t<decltype(dst)>>(GetProcAddress(mod, name));
                return dst != nullptr;
            };

            bool ok = true;
            ok &= res("il2cpp_domain_get", api_.domainGet);
            ok &= res("il2cpp_domain_assembly_open", api_.assemblyOpen);
            ok &= res("il2cpp_assembly_get_image", api_.assemblyGetImage);
            ok &= res("il2cpp_class_from_name", api_.classFromName);
            ok &= res("il2cpp_class_get_methods", api_.classGetMethods);
            ok &= res("il2cpp_class_get_method_from_name", api_.classGetMethod);
            ok &= res("il2cpp_method_get_name", api_.methodGetName);
            ok &= res("il2cpp_method_get_param_count", api_.methodGetParamCount);
            ok &= res("il2cpp_method_get_param", api_.methodGetParam);
            ok &= res("il2cpp_method_is_generic", api_.methodIsGeneric);
            ok &= res("il2cpp_type_get_type", api_.typeGetType);
            ok &= res("il2cpp_class_from_type", api_.classFromType);
            ok &= res("il2cpp_runtime_invoke", api_.runtimeInvoke);
            ok &= res("il2cpp_object_unbox", api_.objectUnbox);
            ok &= res("il2cpp_array_new", api_.arrayNew);
            ok &= res("il2cpp_array_length", api_.arrayLength);
            ok &= res("il2cpp_array_object_header_size", api_.arrayHeaderSize);
            ok &= res("il2cpp_class_get_type", api_.classGetType);
            ok &= res("il2cpp_type_get_object", api_.typeGetObject);
            ok &= res("il2cpp_object_get_class", api_.objectGetClass);
            ok &= res("il2cpp_class_get_name", api_.classGetName);
            ok &= res("il2cpp_string_new", api_.stringNew);
            res("il2cpp_class_get_field_from_name", api_.classGetField);
            res("il2cpp_class_is_assignable_from", api_.classIsAssignableFrom);
            res("il2cpp_class_get_fields", api_.classGetFields);
            res("il2cpp_field_get_name", api_.fieldGetName);
            res("il2cpp_field_get_flags", api_.fieldGetFlags);
            res("il2cpp_field_get_value_object", api_.fieldGetValueObject);
            res("il2cpp_class_get_parent", api_.classGetParent);
            res("il2cpp_class_is_enum", api_.classIsEnum);
            res("il2cpp_class_get_properties", api_.classGetProperties);
            res("il2cpp_property_get_name", api_.propertyGetName);
            res("il2cpp_property_get_get_method", api_.propertyGetGetMethod);

            if (!ok)
            {
                outNote = "Missing one or more required IL2CPP exports";
                return false;
            }

            ResolveUnitySymbols(outNote);
            initialized_.store(true, std::memory_order_release);
            return true;
        }

        bool IsReady() const noexcept
        {
            return initialized_.load(std::memory_order_acquire);
        }

        std::string CaptureGameState();

        std::string DumpTopScreenModelDiag(int maxDepth = 3) const
        {
            Json::Builder j;
            j.BeginObject();
            if (!initialized_.load(std::memory_order_acquire) || !tWindowPresenter_ || !mObjFindObjectsOfType_ || !mWindowGetTopScreen_)
            {
                j.KvBool("ok", false);
                j.KvString("error", "il2cpp_or_window_presenter_not_ready");
                j.EndObject();
                return j.Take();
            }
            void* args[1]{tWindowPresenter_};
            void* arr = Invoke(mObjFindObjectsOfType_, nullptr, args);
            void* topScreen = nullptr;
            std::string topName;
            if (arr)
            {
                const int32_t len = api_.arrayLength(arr);
                const int32_t hdr = api_.arrayHeaderSize();
                for (int32_t i = 0; i < len; ++i)
                {
                    void* pres = Il2CppSeh::SafeReadRefArraySlot(arr, hdr, i);
                    if (!pres) continue;
                    void* scr = Invoke(mWindowGetTopScreen_, pres, nullptr);
                    if (!scr) continue;
                    const char* cls = Il2CppSeh::SafeClassName(api_.objectGetClass, api_.classGetName, scr);
                    if (cls && cls[0])
                    {
                        topScreen = scr;
                        topName = cls;
                        break;
                    }
                }
            }
            j.KvBool("ok", topScreen != nullptr);
            j.KvString("topScreen", topName);
            if (topScreen)
            {
                std::unordered_set<void*> visited;
                j.Key("model");
                WriteDiagObject(topScreen, 0, maxDepth, visited, j);

                // Targeted safe read of ExamParameterModel & JudgeParameter scalar properties
                void* kScr = api_.objectGetClass ? api_.objectGetClass(topScreen) : nullptr;
                const void* mGetParam = FindMethod(kScr, "get_Parameter", 0);
                void* paramObj = mGetParam ? Invoke(mGetParam, topScreen, nullptr) : nullptr;
                if (paramObj)
                {
                    j.Key("examParamProps");
                    j.BeginObject();
                    void* kParam = api_.objectGetClass ? api_.objectGetClass(paramObj) : nullptr;
                    const char* kNames[] = {
                        "RemainTurn", "ExtraTurn", "CurrentTurn", "LimitTurn",
                        "Stamina", "MaxStamina", "ExamCardPlayCount", "TurnCardPlayCount",
                        "IsTurnCardPlayEnd", "IsExamEndComplete"
                    };
                    for (const char* pn : kNames)
                    {
                        std::string gName = std::string("get_") + pn;
                        const void* gm = FindMethod(kParam, gName.c_str(), 0);
                        if (!gm) continue;
                        void* val = Invoke(gm, paramObj, nullptr);
                        j.Key(pn);
                        WriteDiagObject(val, maxDepth, maxDepth, visited, j);
                    }
                    // Also inspect _judgeParameter / JudgeParameter
                    const void* gmJudge = FindMethod(kParam, "get_JudgeParameter", 0);
                    void* judgeObj = gmJudge ? Invoke(gmJudge, paramObj, nullptr) : nullptr;
                    if (!judgeObj && api_.classGetFields && api_.fieldGetName && api_.fieldGetValueObject)
                    {
                        void* iter = nullptr;
                        while (void* f = api_.classGetFields(kParam, &iter))
                        {
                            const char* fn = api_.fieldGetName(f);
                            if (fn && std::strcmp(fn, "_judgeParameter") == 0)
                            {
                                judgeObj = Il2CppSeh::SafeReadField(api_.fieldGetValueObject, f, paramObj);
                                break;
                            }
                        }
                    }
                    if (judgeObj)
                    {
                        j.Key("judgeParam");
                        WriteDiagObject(judgeObj, 0, 1, visited, j);
                    }
                    j.EndObject();
                }
            }
            j.EndObject();
            return j.Take();
        }

        UiSnapshot CaptureSnapshot(int clientW, int clientH, const std::string& filterUtf8)
        {
            UiSnapshot snap;
            snap.snapshotSeq = snapshotSeq_.fetch_add(1, std::memory_order_acq_rel) + 1;
            snap.clientWidth = clientW;
            snap.clientHeight = clientH;

            if (!initialized_.load(std::memory_order_acquire))
            {
                snap.runtimeReady = false;
                snap.error = "IL2CPP runtime not ready";
                return snap;
            }
            snap.runtimeReady = true;

            if (!symbolsResolved_)
            {
                std::string note;
                ResolveUnitySymbols(note);
                if (!symbolsResolved_)
                {
                    snap.error = note.empty() ? "Required Unity UI symbols missing" : note;
                    return snap;
                }
            }

            snap.screenWidth = ReadStaticInt(mScreenGetWidth_, clientW > 0 ? clientW : 720);
            snap.screenHeight = ReadStaticInt(mScreenGetHeight_, clientH > 0 ? clientH : 1280);
            if (snap.clientWidth <= 0) snap.clientWidth = snap.screenWidth;
            if (snap.clientHeight <= 0) snap.clientHeight = snap.screenHeight;

            void* mainCam = mCameraGetMain_ ? Invoke(mCameraGetMain_, nullptr, nullptr) : nullptr;
            snap.activeScene = ReadActiveSceneName();
            void* topScreenObj = nullptr;
            snap.topScreen = ReadTopScreenName(&topScreenObj);
            if (snap.topScreen == "ExamScreenPresenter" && topScreenObj)
            {
                ProbeExamState(topScreenObj, snap.examState);
            }
            else if (snap.topScreen.find("Exam") != std::string::npos)
            {
                snap.examState.present = true;
                snap.examState.available = false;
                snap.examState.sourceKind = "unavailable";
                snap.examState.reason = "unsupported_exam_presenter";
            }

            std::vector<void*> roots;
            std::unordered_set<void*> seenRoots;

            // Primary: active root Canvas instances via Object.FindObjectsOfType(typeof(Canvas))
            if (tCanvas_ && mObjFindObjectsOfType_)
            {
                void* args[1]{tCanvas_};
                if (void* arr = Invoke(mObjFindObjectsOfType_, nullptr, args))
                {
                    const int32_t len = api_.arrayLength(arr);
                    const int32_t hdr = api_.arrayHeaderSize();
                    for (int32_t i = 0; i < len; ++i)
                    {
                        void* canvas = Il2CppSeh::SafeReadRefArraySlot(arr, hdr, i);
                        if (!canvas || !Il2CppSeh::SafeClassName(api_.objectGetClass, api_.classGetName, canvas))
                            continue;
                        if (mCanvasGetRootCanvas_)
                        {
                            void* rootCanvas = Invoke(mCanvasGetRootCanvas_, canvas, nullptr);
                            if (rootCanvas && rootCanvas != canvas) continue;
                        }
                        void* go = Invoke(mCompGetGameObject_, canvas, nullptr);
                        if (!go || !ReadBool(mGoGetActiveInHierarchy_, go, false)) continue;
                        if (seenRoots.insert(go).second) roots.push_back(go);
                    }
                }
            }

            // Fallback: active scene root GameObjects or GameObject.Find("Canvas")
            if (roots.empty() && mSceneMgrGetActiveScene_ && mSceneGetRootGameObjects_)
            {
                if (void* boxedScene = Invoke(mSceneMgrGetActiveScene_, nullptr, nullptr))
                {
                    if (void* unboxedScene = api_.objectUnbox(boxedScene))
                    {
                        if (void* arr = Invoke(mSceneGetRootGameObjects_, unboxedScene, nullptr))
                        {
                            const int32_t len = api_.arrayLength(arr);
                            const int32_t hdr = api_.arrayHeaderSize();
                            for (int32_t i = 0; i < len; ++i)
                            {
                                void* go = Il2CppSeh::SafeReadRefArraySlot(arr, hdr, i);
                                if (!go || !ReadBool(mGoGetActiveInHierarchy_, go, false)) continue;
                                if (seenRoots.insert(go).second) roots.push_back(go);
                            }
                        }
                    }
                }
            }

            if (roots.empty() && mGoFind_ && api_.stringNew)
            {
                void* s = api_.stringNew("Canvas");
                void* a[1]{s};
                if (void* go = Invoke(mGoFind_, nullptr, a))
                {
                    if (ReadBool(mGoGetActiveInHierarchy_, go, false) && seenRoots.insert(go).second)
                        roots.push_back(go);
                }
            }

            void* cornersArr = (kVector3_ && api_.arrayNew) ? api_.arrayNew(kVector3_, 4) : nullptr;
            std::unordered_set<void*> seenTexts;
            std::unordered_set<void*> seenButtons;
            int budget = kMaxNodes;

            for (void* rootGo : roots)
            {
                if (budget <= 0)
                {
                    snap.truncated = true;
                    break;
                }
                void* tr = Invoke(mGoGetTransform_, rootGo, nullptr);
                if (!tr) continue;
                const std::string rootName = ReadObjectName(rootGo);
                WalkTransform(tr, rootName, 0, budget, snap, filterUtf8,
                              mainCam, nullptr, 0, cornersArr, seenTexts, seenButtons);
                if (budget <= 0) snap.truncated = true;
            }

            snap.nodesVisited = kMaxNodes - budget;
            return snap;
        }

    private:
        static constexpr int kMaxDepth = 24;
        static constexpr int kMaxNodes = 6000;
        static constexpr int kIl2CppTypeClass = 0x12;
        static constexpr int kIl2CppTypeValueType = 0x11;

        struct Il2CppApi
        {
            Il2CppSeh::FnDomainGet domainGet{nullptr};
            Il2CppSeh::FnAssemblyOpen assemblyOpen{nullptr};
            Il2CppSeh::FnAssemblyGetImage assemblyGetImage{nullptr};
            Il2CppSeh::FnClassFromName classFromName{nullptr};
            Il2CppSeh::FnClassGetMethods classGetMethods{nullptr};
            Il2CppSeh::FnClassGetMethodFromName classGetMethod{nullptr};
            Il2CppSeh::FnMethodGetName methodGetName{nullptr};
            Il2CppSeh::FnMethodGetParamCount methodGetParamCount{nullptr};
            Il2CppSeh::FnMethodGetParam methodGetParam{nullptr};
            Il2CppSeh::FnMethodIsGeneric methodIsGeneric{nullptr};
            Il2CppSeh::FnTypeGetType typeGetType{nullptr};
            Il2CppSeh::FnClassFromType classFromType{nullptr};
            Il2CppSeh::FnRuntimeInvoke runtimeInvoke{nullptr};
            Il2CppSeh::FnObjectUnbox objectUnbox{nullptr};
            Il2CppSeh::FnArrayNew arrayNew{nullptr};
            Il2CppSeh::FnArrayLength arrayLength{nullptr};
            Il2CppSeh::FnArrayHeaderSize arrayHeaderSize{nullptr};
            Il2CppSeh::FnClassGetType classGetType{nullptr};
            Il2CppSeh::FnTypeGetObject typeGetObject{nullptr};
            Il2CppSeh::FnObjectGetClass objectGetClass{nullptr};
            Il2CppSeh::FnClassGetName classGetName{nullptr};
            Il2CppSeh::FnStringNew stringNew{nullptr};
            Il2CppSeh::FnClassGetField classGetField{nullptr};
            Il2CppSeh::FnClassIsAssignableFrom classIsAssignableFrom{nullptr};
            Il2CppSeh::FnClassGetFields classGetFields{nullptr};
            Il2CppSeh::FnFieldGetName fieldGetName{nullptr};
            Il2CppSeh::FnFieldGetFlags fieldGetFlags{nullptr};
            Il2CppSeh::FnFieldGetValueObject fieldGetValueObject{nullptr};
            Il2CppSeh::FnClassGetParent classGetParent{nullptr};
            Il2CppSeh::FnClassIsEnum classIsEnum{nullptr};
            Il2CppSeh::FnClassGetProperties classGetProperties{nullptr};
            Il2CppSeh::FnPropertyGetName propertyGetName{nullptr};
            Il2CppSeh::FnPropertyGetGetMethod propertyGetGetMethod{nullptr};
        };

        struct GameStateSymbols
        {
            void* livePlayerType{};
            void* timelineClass{};
            void* timelineType{};
            void* directorClass{};
            void* binderClass{};
            void* actorClass{};
            void* actorDescriptorClass{};
            void* executionClass{};
            void* live3dClass{};
            void* controllerField{};
            void* binderField{};
            const void* threeDLive{};
            const void* executionData{};
            const void* started{};
            const void* ended{};
            const void* paused{};
            const void* playing{};
            const void* panorama{};
            const void* master{};
            const void* time{};
            const void* duration{};
            const void* directorState{};
            const void* liveActors{};
            const void* registeredActors{};
            const void* actorIndex{};
            const void* actorDestroyed{};
            const void* actorInstanceId{};
            const void* actorCharacterId{};
        };

        struct ActiveObject
        {
            void* object{};
            bool observed{};
            bool ambiguous{};
        };

        void ResolveGameStateSymbols();
        ActiveObject FindActiveBehaviour(void* type) const;
        void WriteGameActors(Json::Builder& json, void* live3d) const;
        bool IsInstance(void* obj, void* klass) const;
        std::optional<bool> ReadBoolValue(const void* method, void* obj) const;
        const char* ReadLiveState(void* execution, void* director, bool ambiguous, bool livePresent) const;
        void WriteDirectorSeconds(Json::Builder& json, const char* key, const void* method, void* director) const;

        void* FindClass(const char* assembly, const char* ns, const char* cls) const
        {
            if (!api_.domainGet || !api_.assemblyOpen || !api_.assemblyGetImage || !api_.classFromName)
                return nullptr;
            void* dom = api_.domainGet();
            if (!dom) return nullptr;
            void* asmObj = api_.assemblyOpen(dom, assembly);
            if (!asmObj) return nullptr;
            void* img = api_.assemblyGetImage(asmObj);
            if (!img) return nullptr;
            return api_.classFromName(img, ns, cls);
        }

        void* TypeObjectOf(void* klass) const
        {
            if (!klass || !api_.classGetType || !api_.typeGetObject) return nullptr;
            void* t = api_.classGetType(klass);
            return t ? api_.typeGetObject(t) : nullptr;
        }

        const void* FindMethod(void* klass, const char* name, int argCount,
                               int param0TypeCode = -1) const
        {
            if (!klass || !name) return nullptr;
            if (param0TypeCode < 0 && api_.classGetMethod)
            {
                if (const void* m = api_.classGetMethod(klass, name, argCount))
                {
                    if (!api_.methodIsGeneric || !api_.methodIsGeneric(m))
                        return m;
                }
            }
            if (!api_.classGetMethods || !api_.methodGetName || !api_.methodGetParamCount)
                return nullptr;
            void* iter = nullptr;
            while (const void* m = api_.classGetMethods(klass, &iter))
            {
                const char* mName = api_.methodGetName(m);
                if (!mName || std::strcmp(mName, name) != 0) continue;
                if (api_.methodIsGeneric && api_.methodIsGeneric(m)) continue;
                if (static_cast<int>(api_.methodGetParamCount(m)) != argCount) continue;
                if (param0TypeCode >= 0 && argCount >= 1 && api_.methodGetParam && api_.typeGetType)
                {
                    void* p0 = api_.methodGetParam(m, 0);
                    if (!p0 || api_.typeGetType(p0) != param0TypeCode) continue;
                }
                return m;
            }
            return nullptr;
        }

        void ResolveUnitySymbols(std::string& outNote)
        {
            void* kObject = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
            void* kGo = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject");
            void* kComp = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Component");
            void* kBehav = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Behaviour");
            void* kTr = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Transform");
            void* kRectTr = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform");
            kVector3_ = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Vector3");
            void* kCamera = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Camera");
            void* kScreen = FindClass("UnityEngine.CoreModule.dll", "UnityEngine", "Screen");
            void* kSceneMgr = FindClass("UnityEngine.CoreModule.dll", "UnityEngine.SceneManagement", "SceneManager");
            void* kScene = FindClass("UnityEngine.CoreModule.dll", "UnityEngine.SceneManagement", "Scene");

            void* kCanvas = FindClass("UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
            void* kCanvasGroup = FindClass("UnityEngine.UIModule.dll", "UnityEngine", "CanvasGroup");
            void* kUiText = FindClass("UnityEngine.UI.dll", "UnityEngine.UI", "Text");
            void* kSelectable = FindClass("UnityEngine.UI.dll", "UnityEngine.UI", "Selectable");
            void* kButton = FindClass("UnityEngine.UI.dll", "UnityEngine.UI", "Button");
            void* kTmpText = FindClass("Unity.TextMeshPro.dll", "TMPro", "TMP_Text");
            void* kWindowPres = FindClass("quaunity-ui.Runtime.dll", "Qua.UI", "WindowPresenterBase");

            tCanvas_ = TypeObjectOf(kCanvas);
            tCanvasGroup_ = TypeObjectOf(kCanvasGroup);
            tRectTransform_ = TypeObjectOf(kRectTr);
            tTmpText_ = TypeObjectOf(kTmpText);
            tUiText_ = TypeObjectOf(kUiText);
            tSelectable_ = TypeObjectOf(kSelectable);
            tButton_ = TypeObjectOf(kButton);
            tWindowPresenter_ = TypeObjectOf(kWindowPres);

            mObjGetName_ = FindMethod(kObject, "get_name", 0);
            mObjFindObjectsOfType_ = FindMethod(kObject, "FindObjectsOfType", 1, kIl2CppTypeClass);
            mGoFind_ = FindMethod(kGo, "Find", 1);
            mGoGetTransform_ = FindMethod(kGo, "get_transform", 0);
            mGoGetActiveInHierarchy_ = FindMethod(kGo, "get_activeInHierarchy", 0);
            mGoGetComponent_ = FindMethod(kGo, "GetComponent", 1, kIl2CppTypeClass);
            mCompGetGameObject_ = FindMethod(kComp, "get_gameObject", 0);
            mBehavGetEnabled_ = FindMethod(kBehav, "get_isActiveAndEnabled", 0);
            mTrChildCount_ = FindMethod(kTr, "get_childCount", 0);
            mTrGetChild_ = FindMethod(kTr, "GetChild", 1);
            mRectGetWorldCorners_ = FindMethod(kRectTr, "GetWorldCorners", 1);
            mCameraGetMain_ = FindMethod(kCamera, "get_main", 0);
            mCameraWorldToScreen_ = FindMethod(kCamera, "WorldToScreenPoint", 1, kIl2CppTypeValueType);
            mScreenGetWidth_ = FindMethod(kScreen, "get_width", 0);
            mScreenGetHeight_ = FindMethod(kScreen, "get_height", 0);
            mSceneMgrGetActiveScene_ = FindMethod(kSceneMgr, "GetActiveScene", 0);
            mSceneGetName_ = FindMethod(kScene, "get_name", 0);
            mSceneGetRootGameObjects_ = FindMethod(kScene, "GetRootGameObjects", 0);
            mCanvasGetRenderMode_ = FindMethod(kCanvas, "get_renderMode", 0);
            mCanvasGetWorldCamera_ = FindMethod(kCanvas, "get_worldCamera", 0);
            mCanvasGetRootCanvas_ = FindMethod(kCanvas, "get_rootCanvas", 0);
            mCanvasGroupGetAlpha_ = FindMethod(kCanvasGroup, "get_alpha", 0);
            mTmpGetText_ = FindMethod(kTmpText, "get_text", 0);
            mUiTextGetText_ = FindMethod(kUiText, "get_text", 0);
            mSelectableGetInteractable_ = FindMethod(kSelectable, "get_interactable", 0);
            mWindowGetTopScreen_ = FindMethod(kWindowPres, "get_TopScreen", 0);

            symbolsResolved_ =
                mObjGetName_ && mGoGetTransform_ && mGoGetActiveInHierarchy_ &&
                mGoGetComponent_ && mCompGetGameObject_ && mTrChildCount_ && mTrGetChild_;
            if (!symbolsResolved_)
                outNote = "Core Unity Transform/GameObject methods could not be resolved";
        }

        void* Invoke(const void* method, void* obj, void** args) const noexcept
        {
            bool exc = false;
            return Il2CppSeh::SafeInvoke(api_.runtimeInvoke, method, obj, args, &exc);
        }

        int ReadStaticInt(const void* method, int fallback) const noexcept
        {
            if (!method) return fallback;
            void* ret = Invoke(method, nullptr, nullptr);
            int32_t val = fallback;
            return Il2CppSeh::SafeUnboxInt(api_.objectUnbox, ret, val) ? val : fallback;
        }

        int ReadInt(const void* method, void* obj, int fallback) const noexcept
        {
            if (!method || !obj) return fallback;
            void* ret = Invoke(method, obj, nullptr);
            int32_t val = fallback;
            return Il2CppSeh::SafeUnboxInt(api_.objectUnbox, ret, val) ? val : fallback;
        }

        bool ReadBool(const void* method, void* obj, bool fallback) const noexcept
        {
            if (!method || !obj) return fallback;
            void* ret = Invoke(method, obj, nullptr);
            bool val = fallback;
            return Il2CppSeh::SafeUnboxBool(api_.objectUnbox, ret, val) ? val : fallback;
        }

        float ReadFloat(const void* method, void* obj, float fallback) const noexcept
        {
            if (!method || !obj) return fallback;
            void* ret = Invoke(method, obj, nullptr);
            float val = fallback;
            return Il2CppSeh::SafeUnboxFloat(api_.objectUnbox, ret, val) ? val : fallback;
        }

        std::string ReadStringObj(void* strObj) const
        {
            if (!strObj) return {};
            char buf[8192]{};
            const int len = Il2CppSeh::SafeReadIl2CppStringUtf8(strObj, buf, sizeof(buf));
            return len > 0 ? std::string(buf, static_cast<size_t>(len)) : std::string{};
        }

        std::string ReadObjectName(void* obj) const
        {
            if (!obj || !mObjGetName_) return {};
            return ReadStringObj(Invoke(mObjGetName_, obj, nullptr));
        }

        void WriteDiagObject(void* obj, int depth, int maxDepth, std::unordered_set<void*>& visited, Json::Builder& j) const
        {
            if (!obj) { j.Null(); return; }
            void* k = api_.objectGetClass ? api_.objectGetClass(obj) : nullptr;
            if (!k) { j.String("<null_class>"); return; }
            const char* cname = api_.classGetName ? api_.classGetName(k) : "";
            const std::string clsName = cname ? cname : "";
            if (clsName == "String")
            {
                const std::string s = ReadStringObj(obj);
                j.String("<str len=" + std::to_string(s.size()) + ">");
                return;
            }
            void* kType = api_.classGetType ? api_.classGetType(k) : nullptr;
            const int tc = (kType && api_.typeGetType) ? api_.typeGetType(kType) : -1;
            const bool isEnum = api_.classIsEnum && api_.classIsEnum(k);
            if (isEnum || (tc >= 0x02 && tc <= 0x0d))
            {
                if (void* unboxed = api_.objectUnbox ? api_.objectUnbox(obj) : nullptr)
                {
                    if (tc == 0x02)
                    {
                        bool b = false;
                        if (Il2CppSeh::SafeUnboxBool(api_.objectUnbox, obj, b)) { j.Bool(b); return; }
                    }
                    int32_t iv = 0;
                    if (Il2CppSeh::SafeUnboxInt(api_.objectUnbox, obj, iv))
                    {
                        if (isEnum) j.String("<enum:" + clsName + "=" + std::to_string(iv) + ">");
                        else j.Int(iv);
                        return;
                    }
                }
                j.String("<scalar:" + clsName + ">");
                return;
            }
            if (clsName.find("TMP_Text") != std::string::npos || clsName == "Transform" ||
                clsName == "RectTransform" || clsName == "GameObject" || clsName == "Button" ||
                clsName == "Image" || clsName == "Canvas" || clsName == "CancellationTokenSource")
            {
                j.String("<view:" + clsName + ">");
                return;
            }
            if (depth >= maxDepth || !visited.insert(obj).second)
            {
                j.String("<obj:" + clsName + ">");
                return;
            }
            j.BeginObject();
            j.KvString("_type", clsName);
            if (api_.classGetFields && api_.fieldGetName && api_.fieldGetValueObject)
            {
                j.Key("fields");
                j.BeginObject();
                int count = 0;
                for (void* cur = k; cur && count < 40; cur = api_.classGetParent ? api_.classGetParent(cur) : nullptr)
                {
                    const char* pn = api_.classGetName ? api_.classGetName(cur) : "";
                    if (pn && (std::strcmp(pn, "Object") == 0 || std::strcmp(pn, "MonoBehaviour") == 0 || std::strcmp(pn, "Behaviour") == 0))
                        break;
                    void* iter = nullptr;
                    while (void* f = api_.classGetFields(cur, &iter))
                    {
                        if (++count > 40) break;
                        const int flags = api_.fieldGetFlags ? api_.fieldGetFlags(f) : 0;
                        if (flags & 0x0010) continue;
                        const char* fn = api_.fieldGetName(f);
                        if (!fn || !fn[0]) continue;
                        void* fObj = Il2CppSeh::SafeReadField(api_.fieldGetValueObject, f, obj);
                        j.Key(fn);
                        WriteDiagObject(fObj, depth + 1, maxDepth, visited, j);
                    }
                }
                j.EndObject();
            }
            if (depth < 2 &&
                clsName.find("Dictionary") == std::string::npos &&
                clsName.find("List`1") == std::string::npos &&
                api_.classGetProperties && api_.propertyGetName && api_.propertyGetGetMethod)
            {
                j.Key("props");
                j.BeginObject();
                int pcount = 0;
                for (void* cur = k; cur && pcount < 30; cur = api_.classGetParent ? api_.classGetParent(cur) : nullptr)
                {
                    const char* pn = api_.classGetName ? api_.classGetName(cur) : "";
                    if (pn && (std::strcmp(pn, "Object") == 0 || std::strcmp(pn, "MonoBehaviour") == 0 || std::strcmp(pn, "Behaviour") == 0))
                        break;
                    void* iter = nullptr;
                    while (const void* prop = api_.classGetProperties(cur, &iter))
                    {
                        if (++pcount > 30) break;
                        const char* propName = api_.propertyGetName(prop);
                        const void* getter = api_.propertyGetGetMethod(prop);
                        if (!propName || !propName[0] || !getter) continue;
                        if (api_.methodGetParamCount && api_.methodGetParamCount(getter) != 0) continue;
                        if (api_.methodIsGeneric && api_.methodIsGeneric(getter)) continue;
                        void* pObj = Invoke(getter, obj, nullptr);
                        j.Key(propName);
                        WriteDiagObject(pObj, depth + 1, maxDepth, visited, j);
                    }
                }
                j.EndObject();
            }
            j.EndObject();
        }

        std::string ReadActiveSceneName() const
        {
            if (!mSceneMgrGetActiveScene_ || !mSceneGetName_) return {};
            void* boxed = Invoke(mSceneMgrGetActiveScene_, nullptr, nullptr);
            if (!boxed) return {};
            void* unboxed = api_.objectUnbox(boxed);
            if (!unboxed) return {};
            return ReadStringObj(Invoke(mSceneGetName_, unboxed, nullptr));
        }

        std::string ReadTopScreenName(void** outTopScreenObj = nullptr) const
        {
            if (outTopScreenObj) *outTopScreenObj = nullptr;
            if (!tWindowPresenter_ || !mObjFindObjectsOfType_ || !mWindowGetTopScreen_) return {};
            void* args[1]{tWindowPresenter_};
            void* arr = Invoke(mObjFindObjectsOfType_, nullptr, args);
            if (!arr) return {};
            const int32_t len = api_.arrayLength(arr);
            const int32_t hdr = api_.arrayHeaderSize();
            for (int32_t i = 0; i < len; ++i)
            {
                void* pres = Il2CppSeh::SafeReadRefArraySlot(arr, hdr, i);
                if (!pres) continue;
                void* screen = Invoke(mWindowGetTopScreen_, pres, nullptr);
                if (!screen) continue;
                const char* cls = Il2CppSeh::SafeClassName(api_.objectGetClass, api_.classGetName, screen);
                if (cls && cls[0])
                {
                    if (outTopScreenObj) *outTopScreenObj = screen;
                    return std::string(cls);
                }
            }
            return {};
        }

        void ProbeExamState(void* examScreenPresenter, ExamStateSnapshot& out) const
        {
            out.present = true;
            out.available = false;
            out.sourceKind = "unavailable";
            if (!examScreenPresenter || !api_.objectGetClass)
            {
                out.reason = "presenter_null";
                return;
            }
            void* kScr = api_.objectGetClass(examScreenPresenter);
            const void* mGetParam = FindMethod(kScr, "get_Parameter", 0);
            void* paramObj = mGetParam ? Invoke(mGetParam, examScreenPresenter, nullptr) : nullptr;
            if (!paramObj)
            {
                out.reason = "exam_param_null";
                return;
            }
            void* kParam = api_.objectGetClass(paramObj);
            if (!kParam)
            {
                out.reason = "exam_param_class_null";
                return;
            }

            char idBuf[48]{};
            std::snprintf(idBuf, sizeof(idBuf), "exam-0x%llX",
                          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(paramObj)));
            out.examInstanceId = idBuf;

            const int remainTurn = ReadInt(FindMethod(kParam, "get_RemainTurn", 0), paramObj, -1);
            const int extraTurn = ReadInt(FindMethod(kParam, "get_ExtraTurn", 0), paramObj, 0);
            const int currentTurn = ReadInt(FindMethod(kParam, "get_CurrentTurn", 0), paramObj, -1);
            const int stamina = ReadInt(FindMethod(kParam, "get_Stamina", 0), paramObj, -1);
            const int score = ReadInt(FindMethod(kParam, "get_JudgeParameter", 0), paramObj, -1);
            const int cardPlayCount = ReadInt(FindMethod(kParam, "get_ExamCardPlayCount", 0), paramObj, 0);
            const int turnCardPlayCount = ReadInt(FindMethod(kParam, "get_TurnCardPlayCount", 0), paramObj, 0);
            const bool isExamEnd = ReadBool(FindMethod(kParam, "get_IsExamEndComplete", 0), paramObj, false);

            bool isInProgress = true;
            bool isCommandPlaying = false;
            if (const void* mGetSeq = FindMethod(kScr, "get_Sequence", 0))
            {
                if (void* seqObj = Invoke(mGetSeq, examScreenPresenter, nullptr))
                {
                    if (void* kSeq = api_.objectGetClass(seqObj))
                    {
                        isInProgress = ReadBool(FindMethod(kSeq, "get_IsInProgress", 0), seqObj, true);
                        isCommandPlaying = ReadBool(FindMethod(kSeq, "get_IsCommandPlaying", 0), seqObj, false);
                    }
                }
            }

            bool isBusy = false;
            bool isPause = false;
            int seqIdx = 0;
            int postSeqIdx = 0;
            if (const void* mGetModel = FindMethod(kScr, "get_Model", 0))
            {
                if (void* modelObj = Invoke(mGetModel, examScreenPresenter, nullptr))
                {
                    if (void* kModel = api_.objectGetClass(modelObj))
                    {
                        isBusy = ReadBool(FindMethod(kModel, "get_IsBusy", 0), modelObj, false);
                        isPause = ReadBool(FindMethod(kModel, "get_IsPause", 0), modelObj, false);
                        seqIdx = ReadInt(FindMethod(kModel, "get_CurrentPlayerSequenceIndex", 0), modelObj, 0);
                        postSeqIdx = ReadInt(FindMethod(kModel, "get_PostPlayerSequenceIndex", 0), modelObj, 0);
                    }
                }
            }

            if (remainTurn < 0 || stamina < 0 || score < 0)
            {
                out.reason = "model_fields_missing";
                return;
            }

            const int totalRemain = remainTurn + (extraTurn > 0 ? extraTurn : 0);
            const bool stable = isInProgress && !isCommandPlaying && !isBusy && !isExamEnd;

            ExamLogicSig curSig{currentTurn, totalRemain, stamina, score, cardPlayCount, turnCardPlayCount, seqIdx, postSeqIdx};
            if (out.examInstanceId != lastExamInstanceId_)
            {
                lastExamInstanceId_ = out.examInstanceId;
                lastExamSig_ = curSig;
                examStateSeq_ = 1;
            }
            else if (stable && !(curSig == lastExamSig_))
            {
                lastExamSig_ = curSig;
                ++examStateSeq_;
            }

            out.available = isInProgress && !isExamEnd;
            out.sourceKind = "runtime_model";
            out.stateSeq = examStateSeq_;
            out.remainingTurns = totalRemain;
            out.hp = stamina;
            out.score = score;
            out.stable = stable;
            out.modalOpen = isPause;
            out.occluded = isPause;
            out.actionReflected = !isCommandPlaying && !isBusy;
            if (!out.available)
                out.reason = isExamEnd ? "exam_ended" : "exam_not_in_progress";
        }

        void* GetComponent(void* go, void* typeObj) const noexcept
        {
            if (!go || !typeObj || !mGoGetComponent_) return nullptr;
            void* args[1]{typeObj};
            return Invoke(mGoGetComponent_, go, args);
        }

        UiRect ComputeRect(void* go, void* cornersArr, void* canvasCam, int renderMode,
                           void* mainCam, int screenW, int screenH, int clientW, int clientH) const noexcept
        {
            UiRect rect;
            if (!go || !tRectTransform_ || !mRectGetWorldCorners_ || !cornersArr ||
                screenW <= 0 || screenH <= 0 || clientW <= 0 || clientH <= 0)
                return rect;

            void* rt = GetComponent(go, tRectTransform_);
            if (!rt) return rect;

            void* args[1]{cornersArr};
            Invoke(mRectGetWorldCorners_, rt, args);

            Il2CppSeh::Vec3 corners[4]{};
            if (!Il2CppSeh::SafeReadVec3Array(cornersArr, api_.arrayHeaderSize(), 4, corners))
                return rect;

            void* cam = (renderMode == 0) ? nullptr : (canvasCam ? canvasCam : mainCam);
            float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
            const double scaleX = static_cast<double>(clientW) / static_cast<double>(screenW);
            const double scaleY = static_cast<double>(clientH) / static_cast<double>(screenH);

            for (int i = 0; i < 4; ++i)
            {
                Il2CppSeh::Vec3 sp = corners[i];
                if (cam && mCameraWorldToScreen_)
                {
                    void* camArgs[1]{&corners[i]};
                    void* boxed = Invoke(mCameraWorldToScreen_, cam, camArgs);
                    if (!Il2CppSeh::SafeUnboxVec3(api_.objectUnbox, boxed, sp))
                        return UiRect{};
                }
                const float cx = static_cast<float>(sp.x * scaleX);
                const float cy = static_cast<float>((static_cast<double>(screenH) - sp.y) * scaleY);
                if (!std::isfinite(cx) || !std::isfinite(cy)) return UiRect{};
                minX = (std::min)(minX, cx);
                minY = (std::min)(minY, cy);
                maxX = (std::max)(maxX, cx);
                maxY = (std::max)(maxY, cy);
            }

            rect.x = static_cast<int>(std::lround(minX));
            rect.y = static_cast<int>(std::lround(minY));
            rect.w = static_cast<int>(std::lround(maxX - minX));
            rect.h = static_cast<int>(std::lround(maxY - minY));
            rect.cx = rect.x + rect.w / 2;
            rect.cy = rect.y + rect.h / 2;
            rect.valid = (rect.w > 0 && rect.h > 0 &&
                          rect.x < clientW && rect.y < clientH &&
                          rect.x + rect.w > 0 && rect.y + rect.h > 0);
            return rect;
        }

        static bool ContainsSubstring(const std::string& haystack, const std::string& needle)
        {
            if (needle.empty()) return true;
            return haystack.find(needle) != std::string::npos;
        }

        void WalkTransform(void* tr, const std::string& path, int depth, int& budget,
                           UiSnapshot& snap, const std::string& filterUtf8,
                           void* mainCam, void* curCanvasCam, int curRenderMode,
                           void* cornersArr, std::unordered_set<void*>& seenTexts,
                           std::unordered_set<void*>& seenButtons) const
        {
            if (!tr || depth > kMaxDepth || budget <= 0) return;
            --budget;

            void* go = Invoke(mCompGetGameObject_, tr, nullptr);
            if (!go) return;
            if (!ReadBool(mGoGetActiveInHierarchy_, go, false)) return;

            if (void* cg = GetComponent(go, tCanvasGroup_))
            {
                const float alpha = ReadFloat(mCanvasGroupGetAlpha_, cg, 1.0f);
                if (alpha <= 0.01f) return;
            }

            if (void* canvas = GetComponent(go, tCanvas_))
            {
                if (!mBehavGetEnabled_ || ReadBool(mBehavGetEnabled_, canvas, true))
                {
                    curRenderMode = ReadInt(mCanvasGetRenderMode_, canvas, curRenderMode);
                    curCanvasCam = mCanvasGetWorldCamera_ ? Invoke(mCanvasGetWorldCamera_, canvas, nullptr) : curCanvasCam;
                }
            }

            const std::string goName = ReadObjectName(go);
            std::string nodeText;

            auto tryReadText = [&](void* typeObj, const void* getter, const char* kind) {
                if (!typeObj || !getter) return;
                void* comp = GetComponent(go, typeObj);
                if (!comp || seenTexts.count(comp)) return;
                if (mBehavGetEnabled_ && !ReadBool(mBehavGetEnabled_, comp, true)) return;
                std::string text = ReadStringObj(Invoke(getter, comp, nullptr));
                if (text.empty()) return;
                seenTexts.insert(comp);
                if (nodeText.empty()) nodeText = text;
                if (!ContainsSubstring(text, filterUtf8) && !ContainsSubstring(goName, filterUtf8))
                    return;

                UiTextEntry entry;
                entry.kind = kind;
                entry.text = std::move(text);
                entry.name = goName;
                entry.path = path;
                entry.rect = ComputeRect(go, cornersArr, curCanvasCam, curRenderMode, mainCam,
                                         snap.screenWidth, snap.screenHeight, snap.clientWidth, snap.clientHeight);
                snap.texts.push_back(std::move(entry));
            };

            tryReadText(tTmpText_, mTmpGetText_, "tmp_text");
            tryReadText(tUiText_, mUiTextGetText_, "ui_text");

            size_t buttonIdx = static_cast<size_t>(-1);
            if (tSelectable_)
            {
                void* btn = tButton_ ? GetComponent(go, tButton_) : nullptr;
                void* sel = btn ? btn : GetComponent(go, tSelectable_);
                if (sel && !seenButtons.count(sel) &&
                    (!mBehavGetEnabled_ || ReadBool(mBehavGetEnabled_, sel, true)))
                {
                    seenButtons.insert(sel);
                    const bool interactable = mSelectableGetInteractable_
                        ? ReadBool(mSelectableGetInteractable_, sel, true)
                        : true;
                    const UiRect rect = ComputeRect(go, cornersArr, curCanvasCam, curRenderMode, mainCam,
                                                    snap.screenWidth, snap.screenHeight, snap.clientWidth, snap.clientHeight);
                    if (rect.valid && (ContainsSubstring(goName, filterUtf8) || ContainsSubstring(nodeText, filterUtf8)))
                    {
                        UiButtonEntry entry;
                        entry.kind = btn ? "button" : "selectable";
                        entry.name = goName;
                        entry.path = path;
                        entry.label = nodeText;
                        entry.interactable = interactable;
                        entry.rect = rect;
                        buttonIdx = snap.buttons.size();
                        snap.buttons.push_back(std::move(entry));
                    }
                }
            }

            const size_t textsBeforeChildren = snap.texts.size();
            const int childCount = ReadInt(mTrChildCount_, tr, 0);
            for (int i = 0; i < childCount && budget > 0; ++i)
            {
                int idx = i;
                void* args[1]{&idx};
                void* child = Invoke(mTrGetChild_, tr, args);
                if (!child) continue;
                void* childGo = Invoke(mCompGetGameObject_, child, nullptr);
                const std::string childName = childGo ? ReadObjectName(childGo) : std::string{};
                const std::string childPath = childName.empty() ? path : (path + "/" + childName);
                WalkTransform(child, childPath, depth + 1, budget, snap, filterUtf8,
                              mainCam, curCanvasCam, curRenderMode, cornersArr, seenTexts, seenButtons);
            }

            if (buttonIdx != static_cast<size_t>(-1) &&
                snap.buttons[buttonIdx].label.empty() &&
                snap.texts.size() > textsBeforeChildren)
            {
                for (size_t i = textsBeforeChildren; i < snap.texts.size(); ++i)
                {
                    if (!snap.texts[i].text.empty())
                    {
                        snap.buttons[buttonIdx].label = snap.texts[i].text;
                        break;
                    }
                }
            }
        }

        struct ExamLogicSig
        {
            int currentTurn{0};
            int remainTurn{0};
            int stamina{0};
            int score{0};
            int cardPlayCount{0};
            int turnCardPlayCount{0};
            int seqIdx{0};
            int postSeqIdx{0};
            bool operator==(const ExamLogicSig& o) const noexcept
            {
                return currentTurn == o.currentTurn && remainTurn == o.remainTurn &&
                       stamina == o.stamina && score == o.score &&
                       cardPlayCount == o.cardPlayCount && turnCardPlayCount == o.turnCardPlayCount &&
                       seqIdx == o.seqIdx && postSeqIdx == o.postSeqIdx;
            }
        };

        std::atomic<bool> initialized_{false};
        mutable std::atomic<uint64_t> snapshotSeq_{0};
        mutable std::string lastExamInstanceId_;
        mutable ExamLogicSig lastExamSig_{};
        mutable uint64_t examStateSeq_{0};
        bool symbolsResolved_{false};
        bool gameStateSymbolsResolved_{false};
        GameStateSymbols game_{};
        Il2CppApi api_{};

        void* kVector3_{nullptr};
        void* tCanvas_{nullptr};
        void* tCanvasGroup_{nullptr};
        void* tRectTransform_{nullptr};
        void* tTmpText_{nullptr};
        void* tUiText_{nullptr};
        void* tSelectable_{nullptr};
        void* tButton_{nullptr};
        void* tWindowPresenter_{nullptr};

        const void* mObjGetName_{nullptr};
        const void* mObjFindObjectsOfType_{nullptr};
        const void* mGoFind_{nullptr};
        const void* mGoGetTransform_{nullptr};
        const void* mGoGetActiveInHierarchy_{nullptr};
        const void* mGoGetComponent_{nullptr};
        const void* mCompGetGameObject_{nullptr};
        const void* mBehavGetEnabled_{nullptr};
        const void* mTrChildCount_{nullptr};
        const void* mTrGetChild_{nullptr};
        const void* mRectGetWorldCorners_{nullptr};
        const void* mCameraGetMain_{nullptr};
        const void* mCameraWorldToScreen_{nullptr};
        const void* mScreenGetWidth_{nullptr};
        const void* mScreenGetHeight_{nullptr};
        const void* mSceneMgrGetActiveScene_{nullptr};
        const void* mSceneGetName_{nullptr};
        const void* mSceneGetRootGameObjects_{nullptr};
        const void* mCanvasGetRenderMode_{nullptr};
        const void* mCanvasGetWorldCamera_{nullptr};
        const void* mCanvasGetRootCanvas_{nullptr};
        const void* mCanvasGroupGetAlpha_{nullptr};
        const void* mTmpGetText_{nullptr};
        const void* mUiTextGetText_{nullptr};
        const void* mSelectableGetInteractable_{nullptr};
        const void* mWindowGetTopScreen_{nullptr};
    };
}

#include "Il2CppGameState.inl"
