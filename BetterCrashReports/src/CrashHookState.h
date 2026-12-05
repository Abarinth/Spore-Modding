#pragma once

#include <Spore/BasicIncludes.h>
#include <Spore/Anim/IAnimWorld.h>
#include <Spore/App/cMessageManager.h>
#include <Spore/Editors/Editor.h>
#include <Spore/Palettes/AdvancedItemViewer.h>
#include <Spore/Pollinator/cAssetMetadata.h>
#include <Spore/Resource/DatabasePackedFile.h>
#include <Spore/Resource/cResourceManager.h>
#include <Spore/Simulator/SubSystem/GameModeManager.h>
#include <Spore/Simulator/SubSystem/GamePersistenceManager.h>
#include <Spore/Simulator/SimulatorMessages.h>
#include <Spore/Terrain/ITerrainResourceManager.h>

#include "CrashJournal.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

namespace
{
    using namespace BetterCrashReports;

    namespace fs = std::filesystem;
    HMODULE moduleHandle;
    eastl::intrusive_ptr<App::UpdateMessageListener> updateListener;
    
    // Defer resource lookups to the game thread so diagnostics do not enter the loader from worker threads
    DWORD gameThread;
    bool activityHooksInstalled;
    bool messageHookInstalled;
    bool gameLoadHookInstalled;
    bool terrainHookInstalled;
    bool editorSaveHooksInstalled;
    ULONGLONG nextSample;

    // Spore starts the save and writes the prepared model in different updates
    std::optional<Operation> editorSave;
}
