#include "ActivityHooks.inl"
#include "EditorSnapshot.inl"
#include "ReporterProcess.inl"

#include <Spore/Resource/Paths.h>

// The viewer runs outside Spore so it can read the last journal after the game exits

namespace
{
    void Install()
    {
        try
        {
            ModAPI::Log("BetterCrashReports: starting report viewer");
            const auto* appDirectory = Resource::Paths::GetAppDir();
            wchar_t appData[32768];
            const DWORD localLength = GetEnvironmentVariableW(L"LOCALAPPDATA", appData, ARRAYSIZE(appData));
            if (!appDirectory || !*appDirectory || !localLength || localLength >= ARRAYSIZE(appData))
            {
                // TODO : Could the mod function without these paths, just disable certain parts of itself?
                ModAPI::Log("BetterCrashReports: startup stopped (game path or LOCALAPPDATA unavailable)");
                return;
            }

            const auto folder = fs::path(appData) / L"BetterCrashReports";
            fs::create_directories(folder);
            fs::path reporter;
            if (!PublishReporter(folder, reporter))
            {
                ModAPI::Log("BetterCrashReports: startup stopped (could not publish the embedded report viewer)");
                return;
            }

            auto gameFolder = fs::path(appDirectory).lexically_normal();
            // A trailing backslash would escape the closing quote in the viewer command line
            if (!gameFolder.has_filename())
                gameFolder /= L".";
                
            // Back the shared journal with memory so the viewer can read it without an on disk log
            const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                0, sizeof(SharedJournal), nullptr);
            if (mapping)
            {
                sharedJournal = static_cast<SharedJournal*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(SharedJournal)));
            }
            const bool started = sharedJournal && LaunchReporter(reporter, gameFolder, mapping);

            // The mapped view survives closing the handle
            if (mapping)
                CloseHandle(mapping);
            if (!started)
            {
                if (sharedJournal)
                    UnmapViewOfFile(sharedJournal);
                sharedJournal = nullptr;
                ModAPI::Log("BetterCrashReports: could not start the report viewer");
                return;
            }

            gameThread = GetCurrentThreadId();
            Record(L"BetterCrashReports monitoring started");
            ModAPI::Log("BetterCrashReports: report viewer started");
            activityHooksInstalled = InstallActivityHooks();
            if (!activityHooksInstalled)
            {
                Record(L"Pre-action tracking unavailable");
                ModAPI::Log("BetterCrashReports: dependent hook groups skipped (pre-action hooks unavailable)");
            }
            else
            {
                editorSaveHooksInstalled = InstallEditorSaveHooks();
                messageHookInstalled = AttachOperationHook<DispatchGameMessage>("game message",
                    GetAddress(App::cMessageManager, MessageSend));

                // These native methods come from live singleton vtables rather than fixed addresses
                if (auto* persistence = Simulator::cGamePersistenceManager::Get())
                    gameLoadHookInstalled = AttachOperationHook<LoadSavedGame>("saved game load",
                        (*reinterpret_cast<uintptr_t**>(persistence))[0x10 / 4]);
                else
                    ModAPI::Log("BetterCrashReports: saved game load hook skipped (persistence manager unavailable)");

                if (auto* terrain = Terrain::ITerrainResourceManager::Get())
                    terrainHookInstalled = AttachOperationHook<LoadPlanetTerrain>("planet terrain load",
                        (*reinterpret_cast<uintptr_t**>(terrain))[0x14 / 4]);
                else
                    ModAPI::Log("BetterCrashReports: planet terrain load hook skipped (terrain manager unavailable)");

                if (!messageHookInstalled || !gameLoadHookInstalled || !terrainHookInstalled)
                    Record(L"Some gameplay operation hooks were unavailable");

                if (!editorSaveHooksInstalled)
                    Record(L"Editor creation save tracking unavailable");
            }
            updateListener = App::AddUpdateFunction([] {
                try { SampleEditor(); }
                catch (...) { 
                    // A failed snapshot should never interrupt the game update
                }
            });
            const unsigned installed = activityHooksInstalled + editorSaveHooksInstalled +
                messageHookInstalled + gameLoadHookInstalled + terrainHookInstalled;
            ModAPI::Log("BetterCrashReports: SETUP COMPLETE : %u/5 hook groups installed",
                installed);
        }
        catch (...)
        {
            ModAPI::Log("BetterCrashReports: could not initialize crash diagnostics");
        }
    }

    void Dispose()
    {
        if (updateListener)
            App::RemoveUpdateFunction(updateListener);
        {
            // Stop journal writers before releasing the game's view of the shared memory
            const std::lock_guard<std::mutex> lock(journalMutex);
            if (sharedJournal)
                UnmapViewOfFile(sharedJournal);
            sharedJournal = nullptr;
        }
        if (!activityHooksInstalled || DetourTransactionBegin() != NO_ERROR)
            return;
        if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
            LoadCreatureActor::detach() != NO_ERROR ||
            LoadCreationResource::detach() != NO_ERROR ||
            LoadPreview::detach() != NO_ERROR ||
            SetPaintEffect::detach() != NO_ERROR ||
            (editorSaveHooksInstalled && (PrepareEditorSave::detach() != NO_ERROR || WriteEditorSave::detach() != NO_ERROR)) ||
            (messageHookInstalled && DispatchGameMessage::detach() != NO_ERROR) ||
            (gameLoadHookInstalled && LoadSavedGame::detach() != NO_ERROR) ||
            (terrainHookInstalled && LoadPlanetTerrain::detach() != NO_ERROR))
        {
            DetourTransactionAbort();
            return;
        }
        DetourTransactionCommit();
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        moduleHandle = module;
        ModAPI::AddPostInitFunction(Install);
        ModAPI::AddDisposeFunction(Dispose);
    }
    return TRUE;
}
