#pragma once

#include <Spore/CppRevEngBase.h>
#include <Spore/ModAPI.h>

namespace NativeHooks
{
    // These offsets start at the model world itself, before its ILayer interface
    struct WorldLayout
    {
        size_t alphaModelList;
        size_t opaqueModelCount;
        size_t alphaModelCount;
        size_t triangleCount;
    };

    struct EditorTargets
    {
        uintptr_t partDraw;
        uintptr_t modelDraw;
        uintptr_t modelListDraw;
        uintptr_t modelWorldDraw;
        // The same draw hook can be called from several paths, check where it returns
        uintptr_t batchDrawReturn;
        uintptr_t indexedDrawReturn;
        uintptr_t streamedDrawReturn;
        uintptr_t readEditorResource;
        uintptr_t writeEditorResource;
        uintptr_t destroyEditorResource;
        uintptr_t cloneRigblock;
        uintptr_t pickEditorPart;
        WorldLayout world;
    };

    inline EditorTargets GetEditor()
    {
        return {
            Address(ModAPI::ChooseAddress(0x0073FB80, 0x0073EE60)), // partDraw
            Address(ModAPI::ChooseAddress(0x00740AC0, 0x0073FDA0)), // modelDraw
            Address(ModAPI::ChooseAddress(0x00750670, 0x0074F870)), // modelListDraw
            Address(ModAPI::ChooseAddress(0x00753220, 0x00752410)), // modelWorldDraw
            Address(ModAPI::ChooseAddress(0x0075AEDA, 0x0075A04A)), // batchDrawReturn
            Address(ModAPI::ChooseAddress(0x011FC05E, 0x011F991E)), // indexedDrawReturn
            Address(ModAPI::ChooseAddress(0x011FC1D4, 0x011F9A94)), // streamedDrawReturn
            Address(ModAPI::ChooseAddress(0x004BBF40, 0x004BCC10)), // readEditorResource
            Address(ModAPI::ChooseAddress(0x004BC4C0, 0x004BD190)), // writeEditorResource
            Address(ModAPI::ChooseAddress(0x004B95F0, 0x004BA280)), // destroyEditorResource
            Address(ModAPI::ChooseAddress(0x0044F940, 0x0044FC90)), // cloneRigblock
            Address(ModAPI::ChooseAddress(0x0057AD30, 0x0057AF00)), // pickEditorPart
            {0x300, 0x8A4, 0x8A8, 0x8AC} // Model world field offsets shared by both builds
        };
    }

    // Expanded Sporepedia previews have their own model lifetime and scene draw
    struct PreviewTargets
    {
        uintptr_t load;
        uintptr_t loadBuilder;
        uintptr_t unload;
        uintptr_t drawScene;
    };

    inline PreviewTargets GetPreview()
    {
        return {
            Address(ModAPI::ChooseAddress(0x005F3790, 0x005F39C0)), // previewLoad
            Address(ModAPI::ChooseAddress(0x005F57A0, 0x005F5A40)), // builderPreviewLoad
            Address(ModAPI::ChooseAddress(0x005F5890, 0x005F5B30)), // previewUnload
            Address(ModAPI::ChooseAddress(0x0080E040, 0x0080DAF0)) // previewSceneDraw
        };
    }

    struct RuntimeTargets
    {
        uintptr_t createModel;
        uintptr_t deleteModel;
        uintptr_t loadCreature;
        uintptr_t loadBakedCreature;
    };

    inline RuntimeTargets GetRuntime()
    {
        return {
            Address(ModAPI::ChooseAddress(0x0074E320, 0x0074D520)), // runtimeModelCreate
            Address(ModAPI::ChooseAddress(0x00754AC0, 0x00753CB0)), // runtimeModelDelete
            Address(ModAPI::ChooseAddress(0x00A0B8E0, 0x00A0B8E0)), // runtimeCreatureLoad
            Address(ModAPI::ChooseAddress(0x00A0B8A0, 0x00A0B8A0)) // runtimeBakedCreatureLoad
        };
    }

    // Identify the captain copy by its return address because the resource lookup is shared
    inline uintptr_t GetCreationCopyReturn()
    {
        return Address(ModAPI::ChooseAddress(0x0064627A, 0x006463FA));
    }
}
