#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <intrin.h>

#include <array>
#include <cstdint>
#include <cstring>

#include <Spore/App/SPPropertyIDs.h>
#include <Spore/Editors/Editor.h>
#include <Spore/ModAPI.h>

#include "CreatureEditor.h"

// Some additional constants and utilities for handling the Valla focus hook
// Needs to stop jittering when the camera focus changes (because spore hates cameras)

// This is probably the worst hack I've ever written
// This is going to rely on much reversing :-(

namespace
{
    constexpr uintptr_t commitHistoryRva = 0x186410; // GOG VA 0x00586410, where Valla installs its jump
    constexpr uintptr_t setPivotRva = 0x1A1FF0; // GOG VA 0x005A1FF0
    constexpr uintptr_t setDefaultPivotCallRva = 0x18CBF5; // GOG VA 0x0058CBF5
    constexpr uintptr_t cameraEnterReturnRva = 0x3C6518; // GOG VA 0x007C6518
    constexpr uintptr_t setCameraByIdReturnRva = 0x3C6787; // GOG VA 0x007C6787
    constexpr uintptr_t restoreAfterFramingRva = 0x3B7421; // GOG VA 0x007B7421
    constexpr uintptr_t restoreAfterPaletteFramingRva = 0x3B544D; // GOG VA 0x007B544D
    constexpr std::array<uint8_t, 5> setPivotPrologue{0x80, 0x7C, 0x24, 0x10, 0x00}; // GOG VA 0x005A1FF0 (RVA 0x001A1FF0)
    constexpr std::array<uint8_t, 5> setDefaultPivotCall{0xE8, 0xF6, 0x53, 0x01, 0x00}; // GOG VA 0x0058CBF5 (RVA 0x0018CBF5)

    constexpr std::array<uint8_t, 10> restoreAfterFraming{0x8B, 0x17, 0x8B, 0x42, 0x34, 0x55, 0x8B, 0xCF, 0xFF, 0xD0}; // GOG VA 0x007B7417 (RVA 0x003B7417)
    constexpr std::array<uint8_t, 10> restoreAfterPaletteFraming{0x8B, 0x17, 0x8B, 0x42, 0x34, 0x53, 0x8B, 0xCF, 0xFF, 0xD0}; // GOG VA 0x007B5443 (RVA 0x003B5443)

    // Valla_EditorCamFix DLL v1.2
    // https://github.com/Valla-Chan/Spore-Mods/releases/tag/SporeEditorCameraFix
    constexpr uintptr_t vallaCommitHookRva = 0x2940;
    constexpr uintptr_t vallaCameraEnterRva = 0x2570;
    constexpr uintptr_t vallaNativeCameraEnterRva = 0xA668;
    constexpr uintptr_t vallaFocusTargetRva = 0xA60C;
    constexpr uintptr_t vallaCurrentPivotRva = 0xA624;
    constexpr DWORD vallaTimestamp = 0x6A4451D1;
    constexpr DWORD vallaImageSize = 0xD000;
    constexpr std::array<uint8_t, 6> vallaCommitPrologue{0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08}; // Valla DLL RVA 0x2940
    constexpr std::array<uint8_t, 5> vallaCommitRefreshCall{0xE8, 0x9B, 0xF3, 0xFF, 0xFF}; // Valla DLL RVA 0x2990
    constexpr std::array<uint8_t, 6> vallaCameraEnterRefreshCall{0xE8, 0xF9, 0xF6, 0xFF, 0xFF, 0x83}; // Valla DLL RVA 0x2632

    using SetPivot = void(__thiscall*)(Editors::EditorCamera*, Math::Vector3, bool);
    using CameraEnter = void(__thiscall*)(Editors::EditorCamera*);
    SetPivot setPivot = nullptr;
    CameraEnter vallaCameraEnter = nullptr;
    CameraEnter nativeCameraEnter = nullptr;
    uintptr_t sporeBase = 0;
    uintptr_t defaultPivotReturn = 0;
    const Math::Vector3* vallaFocusTarget = nullptr;
    const Math::Vector3* vallaCurrentPivot = nullptr;
    Editors::EditorCamera* initializedCamera = nullptr;
    const Editors::EditorModel* initializedModel = nullptr;

    template<size_t Size>
    bool Matches(uintptr_t address, const std::array<uint8_t, Size>& bytes)
    {
        return std::memcmp(reinterpret_cast<const void*>(address), bytes.data(), bytes.size()) == 0;
    }

    uintptr_t FindVallaModule(uintptr_t gameBase)
    {
        const auto* entry = reinterpret_cast<const uint8_t*>(gameBase + commitHistoryRva);
        if (entry[0] != 0xE9) // Patches GOG VA 0x00586410 with a near JMP
            return 0;

        // An x86 near jump stores a signed displacement from the following instruction
        int32_t displacement;
        std::memcpy(&displacement, entry + 1, sizeof(displacement));
        const auto hook = reinterpret_cast<uintptr_t>(entry + 5) + displacement;
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<const void*>(hook), &region, sizeof(region)) ||
            region.State != MEM_COMMIT)
            return 0;

        // The jump destination must be at the known hook offset within the owning module
        const auto base = reinterpret_cast<uintptr_t>(region.AllocationBase);
        if (hook != base + vallaCommitHookRva)
            return 0;

        // Validate the PE headers and ensure the module matches the expected Valla build
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < sizeof(*dos) || dos->e_lfanew > 0x800)
            return 0;

        const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
        if (pe->Signature != IMAGE_NT_SIGNATURE || pe->FileHeader.TimeDateStamp != vallaTimestamp ||
            pe->OptionalHeader.SizeOfImage != vallaImageSize || !Matches(hook, vallaCommitPrologue) ||
            !Matches(base + 0x2990, vallaCommitRefreshCall) ||
            !Matches(base + 0x2632, vallaCameraEnterRefreshCall))
            return 0;

        return base;
    }

    bool CanPreserveBuildCamera(Editors::cEditor* editor)
    {
        if (!editor || !editor->IsActive() || !editor->IsMode(Editors::Mode::BuildMode) || !IsEditingCreature(*editor))
            return false;
        auto* properties = App::GetAppProperties();
        return properties && properties->GetDirectBool(App::SPPropertyIDs::kEditorEnablePanning);
    }

    __declspec(noinline) void __fastcall KeepFocusedPivot(
        Editors::EditorCamera* camera, void*, Math::Vector3 pivot, bool immediate)
    {
        // Valla has already targeted this but build mode refresh
        // can replace it with the center before the camera uses it
        if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == defaultPivotReturn &&
            (vallaFocusTarget->x != 0.0f || vallaFocusTarget->y != 0.0f || vallaFocusTarget->z != 0.0f) &&
            CanPreserveBuildCamera(Editors::GetEditor()))
            pivot = *vallaCurrentPivot; // Override the pivot with Valla's current pivot to keep focus
        setPivot(camera, pivot, immediate);
    }

    __declspec(noinline) void __fastcall KeepViewAfterFraming(Editors::EditorCamera* camera, void*)
    {
        // Both framing routines temporarily switch cameras
        // The path back goes through SetActiveCameraByID then SetActiveCamera then OnEnter

        // "Slots 0, 3 and 9 are return addresses in this build's x86 stack layout
        // Checking all three confines the pivot fix to the two framing paths"
        const auto* caller = static_cast<const uintptr_t*>(_AddressOfReturnAddress());
        auto* editor = Editors::GetEditor();
        const auto* model = CanPreserveBuildCamera(editor) ? editor->GetEditorModel() : nullptr;

        // The first activation for a model initializes Valla's configured framing

        // if (caller[0] == sporeBase + cameraEnterReturnRva &&
        //     caller[3] == sporeBase + setCameraByIdReturnRva &&
        //     (caller[9] == sporeBase + restoreAfterFramingRva ||
        //      caller[9] == sporeBase + restoreAfterPaletteFramingRva))
        // {

        if (model && model == initializedModel && camera == initializedCamera &&
            caller[0] == sporeBase + cameraEnterReturnRva &&
            caller[3] == sporeBase + setCameraByIdReturnRva &&
            (caller[9] == sporeBase + restoreAfterFramingRva ||
             caller[9] == sporeBase + restoreAfterPaletteFramingRva))
        {
            // Run Spore's camera entry without repeating Valla's pan and focus initialization
            nativeCameraEnter(camera);
            return;
        }

        vallaCameraEnter(camera);
        initializedCamera = camera;
        initializedModel = model;
    }
}

void InstallVallaFocusHook(uintptr_t gameBase)
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(gameBase);
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(gameBase + dos->e_lfanew);
    
    // The camera restore after creature framing is the furthest signature we read
    // Skip the hook if that signature would extend past the loaded game image

    // Autocorrect really wants this to be checked as it could cause a crash without it
    // Seems to work on GOG / Steam
    if (pe->OptionalHeader.SizeOfImage < restoreAfterFramingRva)
    {
        ModAPI::Log("EditorPanStability: Valla focus hook skipped (game image too small for camera code)");
        return;
    }

    // The two framing signatures end immediately before the return addresses inspected by the hooks
    const auto valla = FindVallaModule(gameBase);
    const auto setter = gameBase + setPivotRva;
    const auto call = gameBase + setDefaultPivotCallRva;
    if (!valla || !Matches(setter, setPivotPrologue) || !Matches(call, setDefaultPivotCall) ||
        !Matches(gameBase + restoreAfterFramingRva - restoreAfterFraming.size(), restoreAfterFraming) ||
        !Matches(gameBase + restoreAfterPaletteFramingRva - restoreAfterPaletteFraming.size(), restoreAfterPaletteFraming))
    {
        ModAPI::Log("EditorPanStability: Valla focus hook skipped (unrecognized Valla build or camera code)");
        return;
    }

    vallaFocusTarget = reinterpret_cast<const Math::Vector3*>(valla + vallaFocusTargetRva);
    vallaCurrentPivot = reinterpret_cast<const Math::Vector3*>(valla + vallaCurrentPivotRva);
    nativeCameraEnter = *reinterpret_cast<const CameraEnter*>(valla + vallaNativeCameraEnterRva);
    vallaCameraEnter = reinterpret_cast<CameraEnter>(valla + vallaCameraEnterRva);
    sporeBase = gameBase;
    defaultPivotReturn = call + setDefaultPivotCall.size();
    setPivot = reinterpret_cast<SetPivot>(setter);

    const char* step = "begin transaction";
    LONG status = DetourTransactionBegin();
    if (status == NO_ERROR)
    {
        step = "update thread";
        status = DetourUpdateThread(GetCurrentThread());
        if (status == NO_ERROR)
        {
            step = "attach pivot hook";
            status = DetourAttach(reinterpret_cast<void**>(&setPivot), KeepFocusedPivot);
        }
        if (status == NO_ERROR)
        {
            step = "attach camera entry hook";
            status = DetourAttach(reinterpret_cast<void**>(&vallaCameraEnter), KeepViewAfterFraming);
        }

        if (status == NO_ERROR)
        {
            step = "commit transaction";
            status = DetourTransactionCommit();
        }
        else
            DetourTransactionAbort();
    }

    if (status == NO_ERROR)
        ModAPI::Log("EditorPanStability: Valla focus hook installed");
    else
        ModAPI::Log("EditorPanStability: Valla focus hook could not %s (Detours error %ld)", step, status);
        // Check that the installed Valla DLL is version 1 point 2
}
