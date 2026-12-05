#pragma once

#include <Spore/CppRevEngBase.h>
#include <Spore/ModAPI.h>

namespace CameraHooks
{
    struct IdleTargets
    {
        uintptr_t refresh;
        uintptr_t startReturn;
        uintptr_t endReturn;
    };

    inline IdleTargets GetIdleTargets()
    {
        return {
            Address(ModAPI::ChooseAddress(0x005793D0, 0x005794B0)), // idle camera refresh
            Address(ModAPI::ChooseAddress(0x0057ACF2, 0x0057AEC2)), // idle start return
            Address(ModAPI::ChooseAddress(0x0057AD1A, 0x0057AEEA)) // idle end return
        };
    }

    // The dispatcher handles other camera actions so the drag return identifies the caller
    struct PanTargets
    {
        uintptr_t cameraAction;
        uintptr_t dragReturn;
    };

    inline PanTargets GetPanTargets()
    {
        return {
            Address(ModAPI::ChooseAddress(0x005A2930, 0x005A2BE0)), // camera action dispatcher
            Address(ModAPI::ChooseAddress(0x005A2D84, 0x005A3044)) // mouse drag return
        };
    }
}
