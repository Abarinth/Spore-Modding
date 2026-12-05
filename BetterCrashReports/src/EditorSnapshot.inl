#pragma once

#include "ActivityHooks.inl"

namespace
{
    std::wstring DescribeResource(const ResourceKey& key)
    {
        auto* manager = Resource::IResourceManager::Get();
        if (!manager)
            return KeyText(key) + L" (package lookup unavailable)";
        auto* database = manager->FindDatabase(key);
        if (!database)
            return KeyText(key) + L" (no matching database record)";
        if (database->GetDatabaseType() != Resource::DatabasePackedFile::DATABASE_TYPE)
            return KeyText(key) + L" (non-package database)";

        // Record the package that supplied the resource because mods can override the same key
        const auto& path = static_cast<Resource::DatabasePackedFile*>(database)->mFilePath;
        const std::u16string package = fs::path(path.c_str()).filename().u16string();
        return KeyText(key) + L" in " + std::wstring(package.begin(), package.end());
    }

    const wchar_t* GameModeLabel(uint32_t mode)
    {
        switch (mode)
        {
        case kGGEMode:             return L"Main menu / galaxy screen";
        case kGameCell:           return L"Cell Stage";
        case kGameCreature:       return L"Creature Stage";
        case kGameTribe:          return L"Tribal Stage";
        case kGameCiv:            return L"Civilization Stage";
        case kGameSpace:          return L"Space Stage";
        case kScenarioMode:       return L"Adventure";
        case kLoadGameMode:       return L"Loading a game mode";
        case kGameEditMode:       return L"Adventure editor";
        case kEditorMode:         return L"Creation editor";
        case kGameCinematicsMode: return L"Cinematic";
        default:                  return L"Outside the creation editor";
        }
    }

    void SampleEditor()
    {
        const auto now = GetTickCount64();
        if (now < nextSample)
            return;
        // No need to look up the same resources every frame
        nextSample = now + 200;
        SampleCreatureMetadata();

        static std::wstring previousEditor;
        static ResourceKey previousPart;
        auto* editor = Editors::GetEditor();
        auto* model = editor && editor->IsActive() ? editor->GetEditorModel() : nullptr;

        // State 6 means the save has ended, so close the journal entry if the writer never did
        if (editor && editorSave && editor->field_38C == 6)
        {
            editorSave->Finish(L"editor ended save processing without an observed write");
            editorSave.reset();
        }
        std::wstring state = GameModeLabel(Simulator::GetGameModeID());
        if (model)
        {
            // Large creatures can crash once they start animating
            std::wstring warning = L"";
            if (model->mRigblocks.size() > 255 && model->mModelType == kCreature)
                warning = L" (MAY CRASH WHEN ANIMATING)";

            const auto* mode = editor->IsMode(Editors::Mode::PaintMode) ? L"Paint" :
                editor->IsMode(Editors::Mode::BuildMode) ? L"Build" :
                editor->IsMode(Editors::Mode::PlayMode) ? L"Test Drive" : L"Other";

            state = std::wstring(L"Editor ") + mode + L", model type " + Hex(model->mModelType) +
                L", creation " + KeyText(model->mKey) + L", blocks " + std::to_wstring(model->mRigblocks.size()) + warning;

            if (editor->IsMode(Editors::Mode::PaintMode))
            {
                state += L", paint effects";
                for (const auto effect : model->mSkinEffectIDs)
                    state += L" " + Hex(effect);
            }
        }

        // Idle Paint mode would otherwise keep filling the journal with the same snapshot
        if (state != previousEditor)
        {
            Record(state);
            previousEditor = state;
        }

        const auto* part = model ? editor->mpSelectedPart.get() : nullptr;
        const auto* properties = part ? part->mpPropList.get() : nullptr;
        const ResourceKey key = properties ? properties->GetResourceKey() : ResourceKey{};
        if (key == previousPart)
            return;
        previousPart = key;
        if (!key.instanceID)
            return;

        // Look up package and texture only when the selected resource key changes
        Record(L"Selected part " + KeyText(key));
        Record(L"Part package lookup " + DescribeResource(key));
        constexpr std::array<uint32_t, 6> textureProperties{
            0x02424655, 0x02424656, 0x02424657, 0x02F235D0, 0x02F3B25A, 0x02F3B8EC // Texture property IDs
        };

        for (const auto property : textureProperties)
        {
            ResourceKey texture;
            if (App::Property::GetKey(properties, property, texture) && texture.instanceID && texture.typeID)
                Record(L"Referenced texture " + DescribeResource(texture));
        }
    }
}
