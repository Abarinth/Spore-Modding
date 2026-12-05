#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <intrin.h>

#include <cstdint>

#include <Spore/App/SPPropertyIDs.h>
#include <Spore/Editors/Editor.h>
#include <Spore/ModAPI.h>

#include "CameraHooks.h"
#include "CreatureEditor.h"

void InstallVallaFocusHook(uintptr_t gameBase);

namespace
{
    // The camera action uses 1 for the pan dragging action
    constexpr int panAction = 1;

    using RefreshEditor = void(__thiscall*)(Editors::cEditor*);
    using CameraAction = void(__thiscall*)(Editors::EditorCamera*, int, float, float);
    RefreshEditor refreshEditor = nullptr;
    CameraAction cameraAction = nullptr;
    uintptr_t startIdleReturn = 0;
    uintptr_t endIdleReturn = 0;
    uintptr_t mouseDragReturn = 0;

    template<class Target, class Replacement>
    LONG AttachCameraHook(Target& target, Replacement replacement)
    {
        auto status = DetourTransactionBegin();
        if (status != NO_ERROR)
            return status;
        status = DetourUpdateThread(GetCurrentThread());
        if (status == NO_ERROR)
            status = DetourAttach(reinterpret_cast<void**>(&target), replacement);
        if (status == NO_ERROR)
            return DetourTransactionCommit();
        DetourTransactionAbort();
        return status;
    }

    __declspec(noinline) void __fastcall PreservePanOnIdleRefresh(Editors::cEditor* editor, void*)
    {
        // Other editor actions share this routine
        // The address after call identifies the transition into or out of idle mode
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        if ((caller != startIdleReturn && caller != endIdleReturn) || !editor->IsActive() ||
            (!editor->IsMode(Editors::Mode::BuildMode) && !editor->IsMode(Editors::Mode::PaintMode)) ||
            !IsEditingCreature(*editor))
        {
            // Editor is not active, not in build or paint mode, or not editing a creature
            refreshEditor(editor);
            return;
        }

        auto* properties = App::GetAppProperties();
        auto* camera = properties && properties->GetDirectBool(App::SPPropertyIDs::kEditorEnablePanning)
            ? editor->GetCamera() : nullptr;
        if (!camera)
        {
            // Camera is not available or panning is disabled
            refreshEditor(editor);
            return;
        }

        // Native drag panning updates these two target offsets and the idle refresh reloads
        // their defaults, along with unrelated editor state it needs to update
        const float horizontal = camera->field_3C;
        const float vertical = camera->field_40;
        refreshEditor(editor);

        // A refresh can switch cameras so only restore the offsets to the same camera
        if (editor->GetCamera() == camera)
        {
            camera->field_3C = horizontal;
            camera->field_40 = vertical;
        }
    }

    __declspec(noinline) void __fastcall KeepManualZoomOnPan(Editors::EditorCamera* camera, void*,
        int action, float x, float y)
    {
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        cameraAction(camera, action, x, y);
        if (caller != mouseDragReturn || action != panAction ||
            (x == 0.0f && y == 0.0f) || camera->mbFOVisCurrent)

            // If the pan action is not relevant, or the camera is already in the current FOV state
            // do nothing
            return;

        auto* editor = Editors::GetEditor();
        if (editor && editor->IsActive() &&
            (editor->IsMode(Editors::Mode::BuildMode) || editor->IsMode(Editors::Mode::PaintMode)) &&
            IsEditingCreature(*editor) && editor->GetCamera() == camera)
        {
            // Native manual zoom sets the same flag on the camera to stop automatic movement
            // Camera initialization clears it for the next editor open
            camera->mbFOVisCurrent = true;
        }
    }

    bool InstallIdleHook()
    {
        const auto targets = CameraHooks::GetIdleTargets();
        refreshEditor = reinterpret_cast<RefreshEditor>(targets.refresh);
        startIdleReturn = targets.startReturn;
        endIdleReturn = targets.endReturn;
        const auto status = AttachCameraHook(refreshEditor, PreservePanOnIdleRefresh);
        if (status == NO_ERROR)
            ModAPI::Log("EditorPanStability: Idle camera hook installed");
        else
            ModAPI::Log("EditorPanStability: idle camera hook failed to install (Detours error %ld)", status);
        return status == NO_ERROR;
    }

    bool InstallPanZoomHook()
    {
        // Hook the native action dispatcher beneath valla's mouse move hook
        const auto targets = CameraHooks::GetPanTargets();
        cameraAction = reinterpret_cast<CameraAction>(targets.cameraAction);
        mouseDragReturn = targets.dragReturn;
        const auto status = AttachCameraHook(cameraAction, KeepManualZoomOnPan);
        if (status == NO_ERROR)
            ModAPI::Log("EditorPanStability: pan zoom hook installed");
        else
            ModAPI::Log("EditorPanStability: pan zoom hook failed to install (Detours error %ld)", status);
        return status == NO_ERROR;
    }

    void OnPostInit()
    {
        ModAPI::Log("EditorPanStability: mapping camera hooks");
        // Use Spore's live setting after startup has loaded the configuration
        if (auto* properties = App::GetAppProperties())
            properties->SetBool(App::SPPropertyIDs::kEditorEnablePanning, true);

        const auto gameBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const bool idleInstalled = InstallIdleHook();

        // Only do these if the idle camera hook was successfully installed
        const bool panInstalled = idleInstalled && InstallPanZoomHook();
        if (idleInstalled)
        {
            InstallVallaFocusHook(gameBase);
        }
        else
            ModAPI::Log("EditorPanStability: pan zoom and Valla focus hooks skipped (idle camera hook unavailable)");
        ModAPI::Log("EditorPanStability: SETUP COMPLETE : %u/2 core camera hooks installed",
            static_cast<unsigned>(idleInstalled) + static_cast<unsigned>(panInstalled));
    }
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        ModAPI::AddPostInitFunction(OnPostInit);
    return TRUE;
}
