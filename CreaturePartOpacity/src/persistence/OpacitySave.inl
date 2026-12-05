#pragma once

#include "../editor/EditorLifecycle.inl"
#include "OpacityXml.inl"
#include <Spore/App/Thumbnail_cImportExport.h>
#include <Spore/IO/StreamFixedMemory.h>

namespace
{
    std::vector<uint8_t> GetResourceOpacity(const Resource::ResourceObject* resource)
    {
        const std::lock_guard lock(resourceOpacityMutex);
        const auto found = resourceOpacity.find(resource);
        return found == resourceOpacity.end() ? std::vector<uint8_t>{} : found->second;
    }

    void SetResourceOpacity(const Resource::ResourceObject* resource, std::vector<uint8_t> levels)
    {
        const std::lock_guard lock(resourceOpacityMutex);
        if (levels.empty())
            resourceOpacity.erase(resource);
        else
            resourceOpacity.insert_or_assign(resource, std::move(levels));
    }

    // A creation key can lead to the binary editable model (BEM!!!) under its own resource type
    const Editors::cEditorResource* FindEditorResource(const ResourceKey& key, ResourceObjectPtr& resource)
    {
        if ((!ResourceManager.GetResource(key, &resource) || !resource) &&
            (!ResourceManager.GetResource({key.instanceID, TypeIDs::bem, key.groupID}, &resource) || !resource))
            return nullptr;
        return object_cast<Editors::cEditorResource>(resource.get());
    }

    std::vector<uint8_t> ReadThumbnailOpacity(const Editors::cEditorResource& resource, const ResourceKey& key,
        const Pollinator::cAssetMetadata& asset)
    {
        auto* importer = App::Thumbnail_cImportExport::Get();
        if (!importer)
            return {};

        // Local import and pollination can drop the opacity element when rewriting the creation resource
        const ResourceKey pngKey{key.instanceID, TypeIDs::png, key.groupID};
        auto* database = ResourceManager.FindRecord(pngKey);
        Resource::IRecord* opened = nullptr;
        if (!database || !database->OpenRecord(pngKey, &opened) || !opened)
            return {};

        const IRecordPtr record(opened, false);
        IStreamPtr decoded;
        App::ThumbnailDecodedMetadata png{};
        auto* stream = record->GetStream();
        const bool read = stream && importer->DecodePNG(stream, png, decoded) && decoded;

        // Spore stores imported PNGs under their local resource key even without an online asset ID
        // E.g. dragging them into the game, or putting them into My Spore Creations
        const auto assetID = asset.GetAssetID();
        const bool matches = read && png.typeId == asset.GetAssetKey().typeID &&
            (assetID < 0 || png.assetId == static_cast<uint64_t>(assetID));

        auto xml = matches ? ReadDecodedOpacityXml(*decoded) : std::string{};
        decoded.reset();
        database->CloseRecord(record.get());
        if (xml.empty())
            return {};

        auto levels = DecodeOpacityXml(xml, resource.mBlocks.size() + 1);
        if (levels.empty())
        {
            IO::FixedMemoryStream buffered(xml.data(), xml.size());
            levels = OpacityFooter::Read(buffered, resource);
        }
        return levels;
    }

    std::vector<uint8_t> ReadCaptainSourceOpacity(const Editors::cEditorResource& captain, const ResourceKey& key,
        const ResourceKey& parentKey)
    {
        constexpr uint32_t isSpaceCaptain = 0xC54C543B;

        // Older captains can inherit base opacity if their saved parts still line up
        const auto propertiesGroup = (key.groupID & 0xFFFFE5FFu) | 0xE500u;
        PropertyListPtr properties;
        bool spaceCaptain = false;
        if (captain.mProperties.mModelType != kAdventurerCreature || parentKey.typeID != TypeIDs::crt ||
            parentKey == key || !PropManager.GetPropertyList(key.instanceID, propertiesGroup, properties) ||
            !App::Property::GetBool(properties.get(), isSpaceCaptain, spaceCaptain) || !spaceCaptain)
            return {};

        ResourceObjectPtr resource;
        const auto* parent = FindEditorResource(parentKey, resource);
        if (!parent || !IsCreatureEditor(parent->mProperties.mModelType) ||
            parent->mProperties.mModelType == kAdventurerCreature ||
            !std::equal(captain.mBlocks.begin(), captain.mBlocks.end(), parent->mBlocks.begin(), parent->mBlocks.end(),
                [](const auto& a, const auto& b) {
                    // Consider the blocks equal if their IDs, parent/symmetric, limb type, position, and scale match
                    return a.groupID == b.groupID && a.instanceID == b.instanceID &&
                        a.parentIndex == b.parentIndex && a.symmetricIndex == b.symmetricIndex &&
                        a.limbType == b.limbType && a.position == b.position && a.scale == b.scale;
                }))
            return {};

        auto levels = GetResourceOpacity(parent);
        cAssetMetadataPtr parentAsset;
        if (levels.empty() && Pollinator::GetMetadata(parentKey.instanceID, parentKey.groupID, parentAsset) && parentAsset)
            levels = ReadThumbnailOpacity(*parent, parentKey, *parentAsset);
        return levels;
    }

    std::vector<uint8_t> GetLoadedResourceOpacity(const Editors::cEditorResource& resource, const ResourceKey& key)
    {
        // Prefer a creatures own saved opacity or png before inheriting from a captains base creature
        auto levels = GetResourceOpacity(&resource);
        if (!levels.empty() || !SupportsOpacity(resource.mProperties.mModelType))
            return levels;

        cAssetMetadataPtr asset;
        if (!Pollinator::GetMetadata(key.instanceID, key.groupID, asset) || !asset)
            return {};
        levels = ReadThumbnailOpacity(resource, key, *asset);
        if (levels.empty())
            levels = ReadCaptainSourceOpacity(resource, key, asset->GetParentAssetKey());
        if (!levels.empty())
            SetResourceOpacity(&resource, levels);
        return levels;
    }

    ResourceKey CreatureSourceKey(ResourceKey key)
    {
        // LoadCreatureData uses this bit to synthesize a variant of the base creature
        if (key.groupID == (GroupIDs::CreatureModels | 0x01000000u))
            key.groupID = GroupIDs::CreatureModels;
        if (key.groupID == GroupIDs::CreatureModels)
            key.typeID = TypeIDs::crt;
        return key;
    }

    using ReadPrivateResource = bool(__thiscall*)(Resource::IResourceManager*, const ResourceKey&,
        ResourceObjectPtr*, void*, Resource::Database*, Resource::IResourceFactory*, const ResourceKey*);
    ReadPrivateResource readPrivateResource = nullptr;
    uintptr_t creationCopyReturn = 0;

    bool __fastcall ReadCreationCopy(Resource::IResourceManager* manager, void*, const ResourceKey& key,
        ResourceObjectPtr* result, void* factoryData, Resource::Database* database,
        Resource::IResourceFactory* factory, const ResourceKey* cacheKey)
    {
        const bool loaded = readPrivateResource(manager, key, result, factoryData, database, factory, cacheKey);
        if (loaded && result && *result && key.typeID == TypeIDs::crt &&
            reinterpret_cast<uintptr_t>(_ReturnAddress()) == creationCopyReturn)
        {
            // Read the source png before Spore rekeys the resource for the captain
            if (const auto* creation = object_cast<Editors::cEditorResource>(result->get()))
                GetLoadedResourceOpacity(*creation, key);
        }
        return loaded;
    }

    static_detour(ReadEditorResource, bool(IO::IStream*, Resource::ResourceObject*, uint32_t))
    {
        bool detoured(IO::IStream* stream, Resource::ResourceObject* resource, uint32_t type)
        {
            constexpr uint32_t autoDetectType = UINT32_MAX; // Private loads can let the native reader select the format
            const bool mayReadXml = HasCreationXmlType(type) || type == autoDetectType;
            const int xmlStart = mayReadXml ? stream->GetPosition() : -1;
            const bool result = original_function(stream, resource, type);
            const bool supportedType = mayReadXml || type == Editors::cEditorResource::RESOURCE_TYPE;
            auto* editorResource = result && supportedType
                ? object_cast<Editors::cEditorResource>(resource) : nullptr;
            if (!editorResource)
                return result;

            // Let Spore read its own format before interpreting opacity against the loaded blocks
            auto levels = xmlStart >= 0
                ? DecodeOpacityXml(ReadOpacityXmlText(*stream, xmlStart), editorResource->mBlocks.size() + 1)
                : std::vector<uint8_t>{};
            if (IsCreatureEditor(editorResource->mProperties.mModelType))
            {
                // Strip our paint records before the editor uses them, even if XML supplied the values
                auto paintLevels = OpacityFooter::TakePaintRecords(*editorResource);
                if (levels.empty())
                    levels = std::move(paintLevels);
            }

            // Builders and captain resets can carry opacity in a separate XML trailer
            if (levels.empty() && (IsBuilder(editorResource->mProperties.mModelType) ||
                editorResource->mProperties.mModelType == kAdventurerCreature))
                levels = ReadBinaryOpacityXml(*stream, editorResource->mBlocks.size() + 1);
            if (levels.empty())
                levels = OpacityFooter::Read(*stream, *editorResource);
            SetResourceOpacity(resource, std::move(levels));
            return result;
        }
    };

    static_detour(WriteEditorResource, bool(IO::IStream*, Resource::ResourceObject*, uint32_t))
    {
        bool detoured(IO::IStream* stream, Resource::ResourceObject* resource, uint32_t type)
        {
            const auto levels = GetResourceOpacity(resource);
            if (levels.empty())
                return original_function(stream, resource, type);

            if (HasCreationXmlType(type))
            {
                // The opacity tag goes inside <sporemodel>, before Spore's closing tag
                // Used to be written as a comment at the end of the XML, still read but not written (OpacityFooter)
                auto* memory = new IO::MemoryStream("CreaturePartOpacity XML");

                // The native XML writer takes and releases a stream reference during the save
                const IStreamPtr output = memory;
                memory->SetOption(IO::MemoryStream::kOptionResizeEnabled, 1.0f);
                if (!original_function(output.get(), resource, type))
                    return false;

                // The XML is now in memory, we can modify it before writing to the stream
                auto xml = ReadOpacityXmlText(*output, 0);
                const auto close = xml.rfind(modelXmlClose);
                if (close != xml.npos)
                {
                    xml.insert(close, "\n  " + MakeOpacityElement(levels) + '\n');
                    return static_cast<uint8_t>(stream->Write(xml.data(), xml.size())) != 0;
                }
            }

            const auto* saved = object_cast<Editors::cEditorResource>(resource);
            if (saved && IsCreatureEditor(saved->mProperties.mModelType))
            {
                // Save the 100% reset too, or the captain can pick up the old base opacity
                if (std::all_of(levels.begin(), levels.end(), [](uint8_t level) { return level == fullOpacity; }))
                    return original_function(stream, resource, type) &&
                        (saved->mProperties.mModelType != kAdventurerCreature || WriteBinaryOpacityXml(*stream, levels));

                // Pollination can drop the XML tag when it rebuilds the BEM, but it keeps native paint records
                // Add them to the save copy so Spore and ACP keep using the real paint in the editor
                const cEditorResourcePtr shareCopy = new Editors::cEditorResource();
                shareCopy->SetResourceKey(saved->GetResourceKey());
                shareCopy->mProperties = saved->mProperties;
                shareCopy->mBlocks = saved->mBlocks;

                if (!OpacityFooter::AddPaintRecords(*shareCopy, levels))
                {
                    ModAPI::Log("CreaturePartOpacity: could not store opacity in the creature's paint records");
                    return false;
                }
                return original_function(stream, shareCopy.get(), type);
            }
            if (!original_function(stream, resource, type))
                return false;

            return !saved || !IsBuilder(saved->mProperties.mModelType) || WriteBinaryOpacityXml(*stream, levels);
        }
    };

    using DestroyResource = void(__thiscall*)(Editors::cEditorResource*);
    DestroyResource destroyEditorResource = nullptr;

    void __fastcall DestroyEditorResource(Editors::cEditorResource* resource, void*)
    {
        // Drop the binding before Spore reuses the address
        SetResourceOpacity(resource, {});
        destroyEditorResource(resource);
    }

    member_detour(EditorModelSave, Editors::EditorModel, bool(Editors::cEditorResource*))
    {
        bool detoured(Editors::cEditorResource* resource)
        {
            if (!original_function(this, resource))
                return false;
            std::vector<uint8_t> levels;

            // Save a captains explicit reset to 100% even after its faded part list becomes empty
            const bool isEditedModel = this == editedModel && (HasOpacityEdits() || captainOpacityLoaded);
            const auto* copiedOpacity = loadedOpacity && loadedOpacity->model == this && !mRigblocks.empty() &&
                mRigblocks.front().get() == loadedOpacity->firstPart ? &loadedOpacity->levels : nullptr;

            // Tested this a fair bit and rigidblock order survives saves
            // So we can (hopefully) reliably use the rigblock order for opacity
            // KEEP AN EYE ON THIS in case future updates change the rigblock order during saves !!!!
            if (SupportsOpacity(mModelType) && resource->mBlocks.size() == mRigblocks.size())
            {
                if (isEditedModel)
                {
                    levels.push_back(static_cast<uint8_t>(torsoOpacity));
                    for (const auto& part : mRigblocks)
                        levels.push_back(static_cast<uint8_t>(GetPartOpacity(part.get())));
                }
                else if (copiedOpacity && copiedOpacity->size() == mRigblocks.size() + 1)
                    levels = *copiedOpacity;
            }
            SetResourceOpacity(resource, std::move(levels));
            return true;
        }
    };

    member_detour(EditorModelLoad, Editors::EditorModel, bool(Editors::cEditorResource*))
    {
        bool detoured(Editors::cEditorResource* resource)
        {
            if (!original_function(this, resource))
                return false;

            if (this == editedModel)
                ClearEditorOpacity(this);

            if (loadedOpacity && loadedOpacity->model == this)
                loadedOpacity.reset();

            const auto* editor = Editors::GetEditor();
            const bool isHistory = editor && std::any_of(editor->mEditHistory.begin(), editor->mEditHistory.end(),
                [resource](const auto& entry) { return entry.get() == resource; });
            auto key = CreatureSourceKey(resource->GetResourceKey());

            // An empty undo snapshot means 100%
            // Using the saved png here could bring back opacity we just undid
            auto levels = isHistory ? GetResourceOpacity(resource) : GetLoadedResourceOpacity(*resource, key);
            const auto* request = editor ? editor->mEditorRequest.get() : nullptr;
            if (!isHistory && mModelType == kAdventurerCreature && request && request->mCallingGameModeID == kGameSpace)
            {
                // Some outfitter loads use an unnamed private copy of the requested creation
                const auto requested = CreatureSourceKey(request->mModelKey);
                if (levels.empty() && key.groupID != GroupIDs::CreatureModels &&
                    requested.groupID == GroupIDs::CreatureModels)
                {
                    key = requested;
                    levels = GetLoadedResourceOpacity(*resource, key);
                }
                ModAPI::Log("CreaturePartOpacity: Space Stage captain editor %08X/%08X loaded with %u opacity values",
                    key.groupID, key.instanceID, static_cast<unsigned>(levels.size()));
            }
            if (!SupportsOpacity(mModelType) || levels.size() != mRigblocks.size() + 1 ||
                resource->mBlocks.size() != mRigblocks.size() || mRigblocks.empty())
                return true;

            for (size_t i = 0; i < mRigblocks.size(); ++i)
            {
                const auto& block = resource->mBlocks[i];
                const auto& part = mRigblocks[i];
                if (!part || part->mInstanceID != block.instanceID || part->mGroupID != block.groupID)
                    return true;
            }
            // Keep the values pending until the editor adopts this model and its rigblocks
            loadedOpacity = LoadedOpacity{this, mRigblocks.front().get(), std::move(levels)};
            return true;
        }
    };
}
