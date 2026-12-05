#pragma once

#include <Spore/CppRevEngBase.h>
#include <Spore/ModAPI.h>

namespace NativeHooks
{
    // Preparation queues the save while a later call writes the prepared creation
    struct EditorSaveTargets
    {
        uintptr_t prepare;
        uintptr_t write;
    };

    inline EditorSaveTargets GetEditorSaveTargets()
    {
        // modapi selects the disc or march 2017 (latest) addresses before they are relocated
        // TODO (along with the other mods) : verify if these addresses work on a live disc build?

        return {
            Address(ModAPI::ChooseAddress(0x0057F410, 0x0057F6C0)), // editor save preparation
            Address(ModAPI::ChooseAddress(0x00577570, 0x00577650)) // editor save writer
        };
    }
}
