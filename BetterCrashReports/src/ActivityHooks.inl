#pragma once

#include "CrashHookState.h"
#include "EditorSaveTargets.h"

#include <deque>

// Log the request before calling Spore so it still shows up if the call crashes

namespace
{
    // A native target must belong to the game image and be on a readable executable page
    bool IsReadableGameCode(const MEMORY_BASIC_INFORMATION& memory, HMODULE game)
    {
        constexpr DWORD readableCode = PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        return memory.AllocationBase == game && memory.State == MEM_COMMIT &&
            !(memory.Protect & PAGE_GUARD) && (memory.Protect & readableCode);
    }

    bool IsGameCodeAddress(uintptr_t address)
    {
        MEMORY_BASIC_INFORMATION memory{};
        return address && VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof(memory)) &&
            IsReadableGameCode(memory, GetModuleHandleW(nullptr));
    }

    template<class Hook>
    bool AttachHook(const char* name, uintptr_t address)
    {
        const auto result = Hook::attach(address);
        if (result != NO_ERROR)
            ModAPI::Log("BetterCrashReports: %s attach failed (Detours error %ld)", name, result);
        return result == NO_ERROR;
    }

    template<class Attach>
    bool InstallHookGroup(const char* group, Attach attach)
    {
        // Install the group together so a failure cannot leave its hooks partly active
        auto result = DetourTransactionBegin();
        if (result != NO_ERROR)
        {
            ModAPI::Log("BetterCrashReports: %s hook transaction could not begin (Detours error %ld)", group, result);
            return false;
        }

        result = DetourUpdateThread(GetCurrentThread());
        if (result != NO_ERROR || !attach())
        {
            DetourTransactionAbort();
            if (result != NO_ERROR)
                ModAPI::Log("BetterCrashReports: %s hook thread update failed (Detours error %ld)", group, result);
            ModAPI::Log("BetterCrashReports: %s hooks rolled back", group);
            return false;
        }

        result = DetourTransactionCommit();
        if (result == NO_ERROR)
            ModAPI::Log("BetterCrashReports: %s hooks installed", group);
        else
            ModAPI::Log("BetterCrashReports: %s hook commit failed (Detours error %ld)", group, result);
        return result == NO_ERROR;
    }

    std::optional<size_t> CreatureRigblockCount(const Editors::EditorModel* model)
    {
        if (!model || model->mModelType != kCreature)
            return std::nullopt;
        return model->mRigblocks.size();
    }

    void RecordCreatureRigblocks(const Operation& operation, size_t count) noexcept
    {
        // Above 255 rigblocks is a clue for animation crashes
        constexpr size_t animationThreshold = 255;
        try
        {
            std::wstring details = L"creature rigblocks " + std::to_wstring(count) + L"/" + std::to_wstring(animationThreshold);
            if (count > animationThreshold)
                details = L"WARNING: " + details + L" (" + std::to_wstring(count - animationThreshold) + L" over the usual animation threshold)";
            operation.Progress(details.c_str());
        }
        catch (...) { 
            // No risk
        }
    }

    void RecordCreatureSaveDetails(const Operation& operation, const Editors::EditorModel& model,
        size_t count) noexcept
    {
        RecordCreatureRigblocks(operation, count);
        try
        {
            const auto name = CreatureName(model.mName);
            if (!name.empty())
                operation.Progress((L"creature name: " + name).c_str());
        }
        catch (...) { 
            // No risk
        }
    }

    member_detour(PrepareEditorSave, Editors::cEditor, void(const ResourceKey*, uintptr_t))
    {
        void detoured(const ResourceKey* target, uintptr_t flags)
        {
            // Close the pending save entry first because the editor can retry before it finishes
            if (editorSave)
                editorSave->Finish(L"superseded by a new save request");

            const auto* model = GetEditorModel();
            const auto initialCount = CreatureRigblockCount(model);

            editorSave.emplace(L"Editor creation save", model ? &model->mKey : nullptr);
            if (initialCount)
                RecordCreatureSaveDetails(*editorSave, *model, *initialCount);
            original_function(this, target, flags);

            // Native preparation can call back into editor code
            if (!editorSave)
                return;

            // State 1 means the write was queued so keep the operation ID for the writer hook
            if (field_38C == 1 && mEditorSaveModel)
            {
                editorSave->Progress(L"queued for processing, target", &mEditorSaveModel->mKey);
                const auto preparedCount = CreatureRigblockCount(mEditorSaveModel);
                if (preparedCount && preparedCount != initialCount)
                    RecordCreatureRigblocks(*editorSave, *preparedCount);
            }
            else
            {
                editorSave->Finish(L"editor did not queue a save");
                editorSave.reset();
            }
        }
    };

    member_detour(WriteEditorSave, Editors::cEditor, void())
    {
        void detoured()
        {
            // Log something before the write, even if we missed preparation
            if (!editorSave)
            {
                editorSave.emplace(L"Editor creation save", mEditorSaveModel ? &mEditorSaveModel->mKey : nullptr);
                if (const auto count = CreatureRigblockCount(mEditorSaveModel))
                    RecordCreatureSaveDetails(*editorSave, *mEditorSaveModel, *count);
            }
            editorSave->Progress(L"entering the creation write handler");
            original_function(this);

            // The writer returns void so the journal can only confirm that it returned
            if (editorSave)
            {
                editorSave->Finish(L"creation write handler returned");
                editorSave.reset();
            }
        }
    };

    bool InstallEditorSaveHooks()
    {
        const auto targets = NativeHooks::GetEditorSaveTargets();
        return InstallHookGroup("editor save", [&] {
            return AttachHook<PrepareEditorSave>("editor save preparation", targets.prepare) &&
                AttachHook<WriteEditorSave>("editor save writer", targets.write);
        });
    }

    void RecordKey(const wchar_t* action, const ResourceKey& key) noexcept
    {
        try
        {
            if (key.instanceID && key.instanceID != ResourceKey::kWildcardID)
                Record(std::wstring(action) + KeyText(key));
        }
        catch (...) { 
            // No risk
         }
    }

    constexpr size_t metadataQueueSize = 16; // Maximum number of pending metadata keys to track
    std::deque<ResourceKey> pendingMetadata; // This is a queue of creature asset keys waiting for metadata lookup (their name)
    std::array<ResourceKey, metadataQueueSize> attemptedMetadata; // Cache of recently attempted metadata lookups
    size_t nextMetadataAttempt;

    void RecordMetadataName(const std::wstring& prefix, const ResourceObjectPtr& resource)
    {
        const auto* metadata = object_cast<Pollinator::cAssetMetadata>(resource.get());
        if (metadata && !metadata->IsLocalized())
        {
            const auto name = CreatureName(metadata->mName);
            if (!name.empty())
                Record(prefix + name, false, prefix);
        }
    }

    void RecordCreatureAssetName(const ResourceKey& key, bool queueOnMiss) noexcept
    {
        // Only proceed if this is a valid creature asset key
        if (key.typeID != TypeIDs::crt || !key.instanceID || key.instanceID == ResourceKey::kWildcardID)
            return;

        try
        {
            const std::wstring prefix = L"Creature name " + KeyText(key) + L": ";
            if (HasRecentEvent(prefix))
                return; // Prevent spammed logs

            auto* manager = Resource::IResourceManager::Get();
            if (!manager)
                return;

            ResourceObjectPtr resource;
            const ResourceKey metadataKey{key.instanceID, Pollinator::cAssetMetadata::TYPE, key.groupID};
            // Use Spore's resource cache if it already has the metadata
            if (manager->GetLoadedResource(metadataKey, &resource))
            {
                RecordMetadataName(prefix, resource);
                return;
            }

            // Try cache misses on a later game update so we don't load metadata inside a resource hook
            if (!queueOnMiss || GetCurrentThreadId() != gameThread ||
                std::find(attemptedMetadata.begin(), attemptedMetadata.end(), key) != attemptedMetadata.end() ||
                std::find(pendingMetadata.begin(), pendingMetadata.end(), key) != pendingMetadata.end())
                return;
            pendingMetadata.push_back(key);

            if (pendingMetadata.size() > metadataQueueSize)
                pendingMetadata.pop_front();
        }
        catch (...) { 
             // No risk
        }
    }

    void SampleCreatureMetadata()
    {
        if (GetCurrentThreadId() != gameThread || pendingMetadata.empty())
            return;

        // Check one ID per sample since Spore may already have loaded it while it was queued
        const auto key = pendingMetadata.front();
        pendingMetadata.pop_front();
        // Remember recent attempts in a ring so repeated misses cannot refill the queue immediately
        attemptedMetadata[nextMetadataAttempt] = key;
        nextMetadataAttempt = (nextMetadataAttempt + 1) % attemptedMetadata.size();

        const std::wstring prefix = L"Creature name " + KeyText(key) + L": ";
        if (HasRecentEvent(prefix))
            return;
        const ResourceKey metadataKey{key.instanceID, Pollinator::cAssetMetadata::TYPE, key.groupID};
        ResourceObjectPtr resource;

        if (auto* manager = Resource::IResourceManager::Get(); manager &&
            (manager->GetLoadedResource(metadataKey, &resource) || manager->GetResource(metadataKey, &resource)))
            RecordMetadataName(prefix, resource);
    }

    // TODO : Play around with this and see if there's different ways to capture crashing creature meta

    // The SDK address selects the helper with seven arguments
    // The public signature has five arguments and would unbalance the stack here
    member_detour(LoadCreatureActor, Anim::IAnimWorld,
        Anim::AnimatedCreature*(const ResourceKey*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))
    {
        Anim::AnimatedCreature* detoured(const ResourceKey* key, uintptr_t source, uintptr_t name,
            uintptr_t detail, uintptr_t position, uintptr_t orientation, uintptr_t flags)
        {
            const ResourceKey asset = key ? *key : ResourceKey{};
            // Log the ID first in case the load crashes
            Operation operation(key ? L"Creature actor load" : nullptr, &asset, false);
            auto* result = original_function(this, key, source, name, detail, position, orientation, flags);
            operation.Finish(result ? L"actor returned" : L"no actor");
            // If Spore returns no actor, check for a cached name without queuing a lookup
            if (!result)
                RecordCreatureAssetName(asset, false);
            return result;
        }
    };

    bool IsCreationAsset(uint32_t type)
    {
        switch (type)
        {
        case TypeIDs::crt:
        case TypeIDs::bld:
        case TypeIDs::vcl:
        case TypeIDs::ufo:
        case TypeIDs::cll:
        case TypeIDs::flr:
        case TypeIDs::adventure:
            return true;
        default:
            return false;
        }
    }

    member_detour(LoadCreationResource, Resource::cResourceManager,
        bool(const ResourceKey&, ResourceObjectPtr*, void*, Resource::Database*,
            Resource::IResourceFactory*, const ResourceKey*))
    {
        bool detoured(const ResourceKey& key, ResourceObjectPtr* result, void* factoryData,
            Resource::Database* database, Resource::IResourceFactory* factory, const ResourceKey* cacheKey)
        {
            Operation adventure(key.typeID == TypeIDs::adventure ? L"Adventure asset load" : nullptr, &key);
            if (key.typeID == TypeIDs::bem)
                RecordKey(L"Requesting editable creation ", key);
            else if (key.typeID != TypeIDs::adventure && IsCreationAsset(key.typeID))
            {
                RecordKey(L"Requesting creation asset ", key);
                RecordCreatureAssetName(key, true);
            }
            const bool loaded = original_function(this, key, result, factoryData, database, factory, cacheKey);
            adventure.Finish(loaded ? L"success" : L"no resource");
            return loaded;
        }
    };

    // Record saved creature meta
    void RecordSavedCreature(const ResourceKey& key, const Operation& operation) noexcept
    {
        // Only record saved creature meta for creature assets on the game thread
        if (key.typeID != TypeIDs::crt || GetCurrentThreadId() != gameThread)
            return;

        try
        {
            auto* manager = Resource::IResourceManager::Get();
            if (!manager)
                return;

            const ResourceKey editableKey{key.instanceID, TypeIDs::bem, key.groupID};
            ResourceKey recordKey;
            auto* database = manager->FindRecord(editableKey, &recordKey);
            if (!database || recordKey.typeID != TypeIDs::bem)
                return;

            // Grab the blocks from the creature in case this is causing crashes

            // Read only the BEM header because loading the full creature can trigger the preview crash
            std::array<uint32_t, 4> header{};
            Resource::IRecord* opened = nullptr;
            if (!database->OpenRecord(recordKey, &opened) || !opened)
                return;
            const IRecordPtr record(opened, false);
            auto* stream = record->GetStream();
            const bool read = stream && stream->Read(header.data(), sizeof(header)) == static_cast<int>(sizeof(header));
            database->CloseRecord(record.get());

            constexpr uint32_t bemSignature = 0x48657ED3; // BEM resource format marker
            if (!read || header[0] != bemSignature || header[1] != 5)
                return; // Not a valid BEM header

            // The third header word is the saved block count
            auto details = L"Saved creature has " + std::to_wstring(header[2]) + L" blocks";
            if (header[2] > 255)
                details += L" (above 255 can break animations)";
            operation.Progress(details.c_str());
        }
        catch (...) { 
            // No risk
        }
    }

    member_detour(LoadPreview, Palettes::AdvancedItemViewer, void(const ResourceKey&))
    {
        void detoured(const ResourceKey& key)
        {
            // The viewer also services catalog tiles backed by properties
            const bool creation = key.instanceID && key.instanceID != ResourceKey::kWildcardID &&
                (IsCreationAsset(key.typeID) || key.typeID == TypeIDs::bem);
            Operation operation(creation ? L"Advanced creation preview" : nullptr, &key, false);
            if (creation)
            {
                RecordCreatureAssetName(key, true);
                RecordSavedCreature(key, operation);
            }
            original_function(this, key);
            operation.Finish(L"preview handler returned");
        }
    };

    // Listen to game messages and track dispatch status
    // Not entirely related to creations but might be useful for diagnostics
    member_detour(DispatchGameMessage, App::cMessageManager,
        void(uint32_t, void*, App::IUnmanagedMessageListener*))
    {
        void detoured(uint32_t id, void* data, App::IUnmanagedMessageListener* listener)
        {
            // TODO : add more game message IDs and their corresponding action descriptions?

            const wchar_t* action = nullptr;
            switch (id)
            {
                case Simulator::kMsgSaveGame: action = L"Save game message"; break;
                case Simulator::kMessageLoadGame: action = L"Load game message"; break;
                case Simulator::kMsgRestartAtNest: action = L"Respawn at nest message"; break;
                case Simulator::kMsgHatchAvatarEggs: action = L"Hatch avatar egg message"; break;
                case Simulator::kMsgTribeRestart: action = L"Restart tribe message"; break;
                case Simulator::kMsgEnterEditor: action = L"Enter editor message"; break;
                case Simulator::kMsgSwitchGameMode: action = L"Switch game mode message"; break;
            }

            Operation operation(action);
            original_function(this, id, data, listener);

            // Dispatch returning only confirms the message was sent because listeners may still have work queued
            operation.Finish(L"message dispatched");
        }
    };

    member_detour(LoadSavedGame, Simulator::cGamePersistenceManager, bool(const Simulator::GameLoadParameters&))
    {
        bool detoured(const Simulator::GameLoadParameters& parameters)
        {
            Operation operation(L"Saved game load");
            const bool loaded = original_function(this, parameters);
            operation.Finish(loaded ? L"success" : L"failure");
            return loaded;
        }
    };

    member_detour(LoadPlanetTerrain, Terrain::ITerrainResourceManager,
        bool(const ResourceKey&, ITerrainPtr&, bool, bool, float))
    {
        bool detoured(const ResourceKey& key, ITerrainPtr& terrain, bool flag, bool singleStep, float limit)
        {
            Operation operation(L"Planet terrain load", &key);
            const bool loaded = original_function(this, key, terrain, flag, singleStep, limit);
            operation.Finish(loaded ? L"success" : L"failure");
            return loaded;
        }
    };

    template<class Hook>
    bool AttachOperationHook(const char* name, uintptr_t address)
    {
        // Could go very wrong if the address is not the expected game code address, either that
        // or it won't do anything at all

        // Check the address to ensure it's valid and belongs to readable game code memory

        // If not, skips to the next hook installation
        if (!IsGameCodeAddress(address))
        {
            ModAPI::Log("BetterCrashReports: %s hook skipped (target %p is not readable game code)",
                name, reinterpret_cast<const void*>(address));
            return false;
        }
        return InstallHookGroup(name, [&] { return AttachHook<Hook>(name, address); });
    }

    // Track paint effects like creature coats
    member_detour(SetPaintEffect, Editors::EditorModel, void(int, uint32_t))
    {
        void detoured(int layer, uint32_t effect)
        {
            std::optional<Operation> operation;

            try
            {
                // Track layers zero through two since these are the ones most likely to crash with a modded coat
                if (layer >= 0 && layer < 3 && mSkinEffectIDs[layer] != effect)
                {
                    const auto* editor = Editors::GetEditor();
                    if (editor && editor->IsActive() && editor->IsMode(Editors::Mode::PaintMode) &&
                        editor->GetEditorModel() == this)
                    {
                        const auto action = L"Setting paint effect " + Hex(effect) + L" on layer " +
                            std::to_wstring(layer + 1) + L", creation " + KeyText(mKey);
                        operation.emplace(action.c_str(), nullptr, false);
                    }
                }
            }
            catch (...) { 
                // No risk
            }

            original_function(this, layer, effect);
            if (operation)
                operation->Finish(L"paint handler returned");
        }
    };

    bool InstallActivityHooks()
    {
        const auto actor = GetAddress(Anim::IAnimWorld, LoadCreature);
        const auto resource = GetAddress(Resource::cResourceManager, GetResource);
        const auto preview = GetAddress(Palettes::AdvancedItemViewer, Load);
        const auto paint = GetAddress(Editors::EditorModel, SetSkinEffect);

        return InstallHookGroup("pre-action", [&] {
            return AttachHook<LoadCreatureActor>("creature actor load", actor) &&
                AttachHook<LoadCreationResource>("creation resource load", resource) &&
                AttachHook<LoadPreview>("advanced creation preview", preview) &&
                AttachHook<SetPaintEffect>("paint effect change", paint);
        });
    }
}
