#pragma once

#include "../persistence/OpacitySave.inl"

namespace
{
    std::vector<int> MatchPreviewBlocks(const Editors::cEditorResource& resource,
        const Editors::cCreatureDataResource& data, bool editorActor)
    {
        const auto& saved = resource.mBlocks;
        const auto& baked = data.mRigblocks;
        // Index by baked block ID and use -1 until a saved part matches
        std::vector<int> matches(baked.size(), -1);
        const auto savedRoot = std::find_if(saved.begin(), saved.end(), [](const auto& block)
        {
            return block.parentIndex == -1;
        });
        const auto bakedRoot = std::find_if(baked.begin(), baked.end(), [&](const auto& block)
        {
            return savedRoot != saved.end() && block.mParentIndex == -1 &&
                block.mInstanceID == savedRoot->instanceID && block.mGroupID == savedRoot->groupID;
        });
        if (bakedRoot == baked.end())
            return matches;

        // Match in bind space. The bake moves the creature and reorders its blocks
        const auto translation = bakedRoot->mPosition - savedRoot->position;
        for (const auto& block : baked)
        {
            if (block.mIndex < 0 || static_cast<size_t>(block.mIndex) >= matches.size())
                continue;
            const auto position = block.mPosition - translation;
            int match = -1;
            for (size_t i = 0; i < saved.size(); ++i)
            {
                const auto& candidate = saved[i];
                const auto delta = candidate.position - position;
                if (candidate.instanceID != block.mInstanceID || candidate.groupID != block.mGroupID ||
                    std::abs(delta.x) > 0.001f || std::abs(delta.y) > 0.001f || std::abs(delta.z) > 0.001f)
                    continue;
                if (match != -1)
                {
                    match = -1;
                    break;
                }
                match = static_cast<int>(i);
            }
            if (match == -1 && editorActor)
            {
                // A unique key survives an editor pose change but repeated keys still need a position match
                const auto savedWithKey = [&](const auto& candidate)
                    { return candidate.instanceID == block.mInstanceID && candidate.groupID == block.mGroupID; };
                if (std::count_if(baked.begin(), baked.end(), [&](const auto& other)
                    { return other.mInstanceID == block.mInstanceID && other.mGroupID == block.mGroupID; }) == 1 &&
                    std::count_if(saved.begin(), saved.end(), savedWithKey) == 1)
                    match = static_cast<int>(std::find_if(saved.begin(), saved.end(), savedWithKey) - saved.begin());
            }
            matches[block.mIndex] = match;
        }
        return matches;
    }

    UINT PartTriangleCount(const Editors::cEditorResourceBlock& part, std::vector<UINT>* meshes = nullptr);

    std::optional<PreviewOpacity> BuildAnimatedOpacity(Anim::AnimatedCreature& actor,
        const Editors::cEditorResource& saved, const Editors::cCreatureDataResource& baked,
        const std::vector<uint8_t>& levels, bool editorActor)
    {
        auto* model = actor.GetModel();
        auto* world = actor.GetModelWorld();
        const auto* animation = actor.p_cid;
        if (!model || !world || !animation || levels.size() != saved.mBlocks.size() + 1 ||
            std::all_of(levels.begin(), levels.end(), [](auto level) { return level == fullOpacity; }))
            return {};
        const auto matches = MatchPreviewBlocks(saved, baked, editorActor);
        PreviewOpacity preview{world, model, animation};
        if (editorActor)
            preview.editorAttachmentLevels.resize(matches.size(), fullOpacity);

        // Region zero is the torso so add an opaque fallback for unknown attachment joints when the torso is faded
        preview.levels.push_back(levels.front());
        preview.regions.resize(matches.size());
        preview.limbGroups.push_back(0);
        if (levels.front() != fullOpacity)
        {
            preview.opaqueRegion = preview.levels.size();
            preview.levels.push_back(fullOpacity);
            preview.limbGroups.push_back(preview.opaqueRegion);
        }
        std::vector<size_t> regionsByPart(saved.mBlocks.size());
        std::vector<size_t> groupsByRoot(saved.mBlocks.size());
        std::vector<const Editors::cCreatureDataResource::RigblockData*> bakedByID(matches.size());
        for (const auto& block : baked.mRigblocks)
            if (block.mIndex >= 0 && static_cast<size_t>(block.mIndex) < bakedByID.size())
                bakedByID[block.mIndex] = &block;
        for (auto part = bakedByID.rbegin(); part != bakedByID.rend() && *part &&
            ((*part)->mFlags & Editors::cCreatureDataResource::kFlagIsBaked); ++part)
            ++preview.mergedJointCount;

        const auto retainedJointCount = bakedByID.size() - preview.mergedJointCount;
        const auto inheritsFadedJoint = [&](const Editors::cCreatureDataResource::RigblockData& detail)
        {
            // A baked attachment can use an ancestor's joint after its own joint is removed
            auto parent = detail.mParentIndex;
            for (size_t remaining = bakedByID.size(); remaining && parent >= 0 &&
                size_t(parent) >= retainedJointCount && size_t(parent) < bakedByID.size(); --remaining)
            {
                const auto* merged = bakedByID[parent];
                if (!merged)
                    return false;
                parent = merged->mParentIndex;
            }
            if (parent < 0 || size_t(parent) >= retainedJointCount)
                return false;
            const auto matched = matches[parent];
            return matched >= 0 && levels[matched + 1] != fullOpacity;
        };

        bool needsAttachmentSkin = preview.levels.front() != fullOpacity;
        std::map<std::pair<uint32_t, uint32_t>, UINT> sourceTriangles;
        const auto* table = animation->field_2C0;
        for (const auto& animated : animation->blocks)
        {
            const auto* block = animated.pBlock;
            if (!block || block->blockID < 0 || static_cast<size_t>(block->blockID) >= matches.size())
                continue;
            const auto id = static_cast<size_t>(block->blockID);
            const int matched = matches[id];
            if (matched < 0 || (block->capabilities.capFlags & Anim::CreatureBlock::kCapFlagSpine))
                continue;
            const auto& part = saved.mBlocks[matched];
            if (part.instanceID != block->instanceID || part.groupID != block->groupID)
                continue;
            const auto level = levels[matched + 1];
            const auto* attachment = table && id < table->models.size() ? table->models[id].pModel.get() : nullptr;

            // Separate attachments get a model entry while baked parts need a region in the skin
            if (editorActor)
                preview.editorAttachmentLevels[id] = level;
            if (attachment && attachment != model && level != fullOpacity)
            {
                preview.attachments.insert_or_assign(attachment, level);
            }
            auto& region = regionsByPart[matched];
            if (!region)
            {
                region = preview.levels.size();
                preview.levels.push_back(static_cast<uint8_t>(level));

                // Group soft limb segments for the bone vote while keeping a level for each segment
                const auto root = part.limbType == Editors::kLimbTypeMuscle || part.limbType == Editors::kLimbTypeTentacle
                    ? OpacityFooter::SavedLimbRoot(saved, matched) : static_cast<size_t>(matched);
                auto& group = groupsByRoot[root];
                if (!group)
                    group = region;
                preview.limbGroups.push_back(group);
            }
            preview.regions[id] = region;
            const auto* bakedPart = bakedByID[id];
            if (bakedPart && (bakedPart->mFlags & Editors::cCreatureDataResource::kFlagIsBaked) &&
                part.limbType == Editors::kLimbTypeNA && std::isfinite(bakedPart->mScale) && bakedPart->mScale > 0)
            {
                const bool inheritsFade = !editorActor && level == fullOpacity && levels.front() == fullOpacity &&
                    id >= retainedJointCount && inheritsFadedJoint(*bakedPart);
                UINT triangleCount = 0;

                // Opaque parts need their own geometry match if the bake gives them a faded joint
                if (level != fullOpacity || levels.front() != fullOpacity || inheritsFade || part.groupID != creaturePartsGroup)
                {
                    const auto [entry, inserted] = sourceTriangles.try_emplace(std::make_pair(part.groupID, part.instanceID));
                    if (inserted)
                        entry->second = PartTriangleCount(part);
                    triangleCount = entry->second;
                }
                preview.bakedDetails.push_back({bakedPart->mBoundingBox, bakedPart->mTotalOrientation,
                    bakedPart->mPosition, bakedPart->mScale, region, triangleCount, id, inheritsFade});
            }
            if (block->submeshIndex >= 0 && part.limbType == Editors::kLimbTypeNA)
            {
                preview.attachmentSkin.push_back({part.instanceID, part.groupID, block->submeshIndex, region});
                needsAttachmentSkin |= level != fullOpacity;
            }
        }

        // The shell matcher searches in baked block order while attachment joints follow submesh order
        std::sort(preview.bakedDetails.begin(), preview.bakedDetails.end(),
            [](const auto& a, const auto& b) { return a.blockID < b.blockID; });
        if (needsAttachmentSkin)
            std::sort(preview.attachmentSkin.begin(), preview.attachmentSkin.end(),
                [](const auto& a, const auto& b) { return a.submesh < b.submesh; });
        else
            preview.attachmentSkin.clear();
        if (std::any_of(preview.levels.begin(), preview.levels.end(), [](auto level) { return level != fullOpacity; }) ||
            !preview.attachments.empty())
            return preview;
        return {};
    }

    std::optional<PreviewOpacity> BuildEditorActorOpacity(Editors::EditorModel& source,
        Anim::AnimatedCreature& actor, const Editors::cCreatureDataResource& baked)
    {
        const auto& parts = editedModel->mRigblocks;
        if (source.mRigblocks.size() != parts.size())
            return {};

        // Check that the save copy still lines up with the live parts before taking their opacity values
        const cEditorResourcePtr saved = new Editors::cEditorResource();
        source.Save(saved.get());
        if (saved->mBlocks.size() != parts.size())
            return {};
        std::vector<uint8_t> levels;
        levels.reserve(parts.size() + 1);
        levels.push_back(static_cast<uint8_t>(torsoOpacity));
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto& part = parts[i];
            const auto& block = saved->mBlocks[i];
            if (!part || part->mInstanceID != block.instanceID || part->mGroupID != block.groupID)
                return {};
            levels.push_back(static_cast<uint8_t>(GetPartOpacity(part.get())));
        }
        return BuildAnimatedOpacity(actor, *saved, baked, levels, true);
    }

    PreviewOpacity* GetEditorAnimationOpacity(Editors::cEditor& editor, Anim::AnimatedCreature& actor)
    {
        // Build mode can switch to the animated actor, which needs its own part map
        const auto* editorSkin = editor.GetSkin();
        const auto* skin = editorSkin ? (editorSkin->mpMeshHQ ? editorSkin->mpMeshHQ : editorSkin->mpMesh) : nullptr;
        auto* model = actor.GetModel();
        const auto* baked = skin ? skin->mpCreatureData : nullptr;
        if (!model || !actor.p_cid || !baked)
            return nullptr;

        auto& cached = editorAnimationOpacity;
        if (cached.model != model || cached.animation != actor.p_cid || cached.baked != baked)
            cached = {model, actor.p_cid, baked, BuildEditorActorOpacity(*editedModel, actor, *baked)};
        return cached.opacity ? &*cached.opacity : nullptr;
    }

    std::optional<PreviewOpacity> BuildThumbnailOpacity(Editors::cEditor& editor, const void* world)
    {
        // The offscreen card pass uses a second actor made from the save model
        if ((editor.field_38C != 4 && editor.field_38C != 5) || !editor.field_154 ||
            !editor.mEditorSaveModel || !editor.GetAnimWorld() || editor.field_368 <= 0)
            return {};
        auto* actor = editor.GetAnimWorld()->GetAnimatedCreature(editor.field_368);
        const auto* skin = editor.field_154->GetMesh(1);
        if (!actor || actor->GetModelWorld() != world || !skin || !skin->mpCreatureData)
            return {};
        return BuildEditorActorOpacity(*editor.mEditorSaveModel, *actor, *skin->mpCreatureData);
    }

    std::optional<PreviewOpacity> ReadAnimatedOpacity(const ResourceKey& key,
        Anim::AnimatedCreature& actor, const Editors::cCreatureDataResource* baked = nullptr)
    {
        const auto sourceKey = CreatureSourceKey(key);
        if (sourceKey.typeID != TypeIDs::crt || !actor.GetModel() || !actor.p_cid)
            return {};
        ResourceObjectPtr resource;
        const auto* saved = FindEditorResource(sourceKey, resource);
        if (!saved)
            return {};
        const auto levels = GetLoadedResourceOpacity(*saved, sourceKey);
        if (levels.empty())
            return {};
        // Use the bake to map the saved opacity back to parts
        eastl::intrusive_ptr<Editors::cCreatureDataResource> loaded;
        if (!baked)
        {
            Editors::cCreatureDataResource* data = nullptr;
            auto dataKey = key;
            if (!Editors::cEditor::LoadCreatureData(&dataKey, &data) || !data)
                return {};
            loaded = eastl::intrusive_ptr<Editors::cCreatureDataResource>(data, false);
            baked = data;
        }
        auto opacity = BuildAnimatedOpacity(actor, *saved, *baked, levels, false);
        if (opacity)
            opacity->creationKey = key;
        return opacity;
    }

    Anim::AnimatedCreature* __fastcall LoadPreview(void* owner, void*, const ResourceKey& key, int lod, int animation)
    {
        previewOpacities.erase(owner);
        // Mark nested loads so the runtime hooks leave preview bindings to this loader
        const bool previous = std::exchange(loadingPreview, true);
        auto* actor = loadPreview(owner, key, lod, animation);
        loadingPreview = previous;
        if (actor)
        {
            if (auto opacity = ReadAnimatedOpacity(key, *actor))
            {
                // The shell matcher needs the full face count, which simplified meshes can change
                if (NeedsBakedDetailShells(*opacity))
                    actor->GetModelWorld()->SetLOD(actor->GetModel(), 0);
                previewOpacities.insert_or_assign(owner, std::move(*opacity));
            }
        }
        return actor;
    }

    UINT PartTriangleCount(const Editors::cEditorResourceBlock& part, std::vector<UINT>* meshes)
    {
        // Read the original part mesh to recover its triangle count before the bake
        constexpr uint32_t modelMeshLOD0 = 0x00F9EFBB;
        PropertyListPtr properties;
        ResourceKey key;
        if (!PropManager.GetPropertyList(part.instanceID, part.groupID, properties) ||
            !App::Property::GetKey(properties.get(), modelMeshLOD0, key) ||
            key.typeID != RenderWare::RenderWareFile::TYPE)
            return 0;
        ResourceObjectPtr resource;
        if (!ResourceManager.GetPrivateResource(key, &resource) || !resource)
            return 0;
        const auto* file = static_cast<const RenderWare::RenderWareFile*>(resource.get());
        if (!file->mpHeader || !file->mpHeader->mpSectionInfos)
            return 0;

        UINT triangles = 0;
        for (size_t i = 0; i < file->mpHeader->mnSectionCount; ++i)
        {
            const auto& section = file->mpHeader->mpSectionInfos[i];
            if (section.typeCode != RenderWare::Mesh::RW_TYPE)
                continue;
            const auto* mesh = static_cast<const RenderWare::Mesh*>(section.mpData);
            if (!mesh || mesh->primitiveType != D3DPT_TRIANGLELIST || mesh->indicesCount % 3 ||
                mesh->indicesCount / 3 > UINT_MAX - triangles)
                return 0;
            const auto count = mesh->indicesCount / 3;
            triangles += count;
            if (meshes && count)
                meshes->push_back(count);
        }
        return triangles;
    }

    // Space stage (ingame) remaps the model configuration group for flight while saved parts still use the UFO group
    constexpr uint32_t spaceStageUfoGroup = (GroupIDs::UfoModels & 0xFFFF72FFu) | 0x7200u;

    std::optional<BuilderPreviewOpacity> ReadBuilderOpacity(void* owner, Graphics::Model& model,
        uint32_t instance, uint32_t group)
    {
        auto* world = model.GetModelWorld();
        if (!world)
            return {};

        uint32_t type;
        if (group == spaceStageUfoGroup)
            group = GroupIDs::UfoModels;
        switch (group)
        {
        case GroupIDs::BuildingModels: type = TypeIDs::bld; break;
        case GroupIDs::VehicleModels: type = TypeIDs::vcl; break;
        case GroupIDs::UfoModels: type = TypeIDs::ufo; break;
        default: return {};
        }

        ResourceObjectPtr resource;
        const auto* saved = FindEditorResource({instance, type, group}, resource);
        if (!saved || !IsBuilder(saved->mProperties.mModelType))
            return {};
        const auto levels = GetLoadedResourceOpacity(*saved, {instance, type, group});
        if (levels.size() != saved->mBlocks.size() + 1 ||
            std::all_of(levels.begin() + 1, levels.end(), [](auto level) { return level == fullOpacity; }))
            return {};

        // The original bake appends the complete triangle lists in the order of the saved parts
        // The simplified LODs may weld triangles from different parts
        BuilderPreviewOpacity opacity{owner, world, &model, {}, {instance, TypeIDs::gmdl, group},
            IsSeaVehicleEditor(saved->mProperties.mModelType), {}, {}};

        // Reuse the source mesh counts when a creation uses the same part more than once
        std::map<std::pair<uint32_t, uint32_t>, std::pair<UINT, std::vector<UINT>>> counts;
        UINT total = 0;
        for (size_t i = 0; i < saved->mBlocks.size(); ++i)
        {
            const auto& block = saved->mBlocks[i];
            const auto [count, inserted] = counts.try_emplace(std::make_pair(block.groupID, block.instanceID));
            auto& [triangles, sourceMeshes] = count->second;
            if (inserted)
                triangles = PartTriangleCount(block, &sourceMeshes);

            // Every triangle needs three indices so bound the combined range before storing the part
            if (!triangles || triangles > UINT_MAX / 3 - total)
                return {};
                
            opacity.parts.push_back({triangles, levels[i + 1], block.symmetricIndex, block.position.x, sourceMeshes});
            total += triangles;
        }
        return opacity;
    }

    Graphics::Model* __fastcall LoadBuilderPreview(void* owner, void*, uint32_t instance, uint32_t group)
    {
        builderPreviewOpacity.reset();
        const bool previous = std::exchange(loadingPreview, true);
        auto* model = loadBuilderPreview(owner, instance, group);
        loadingPreview = previous;

        if (model)
            builderPreviewOpacity = ReadBuilderOpacity(owner, *model, instance, group);
        if (builderPreviewOpacity)
        {
            // Keep the preview model alive while its mesh layout still refers to it
            builderPreviewOpacity->retainedPreviewModel = model;
            builderPreviewOpacity->world->SetLOD(model, 0);
        }
        return model;
    }

    Graphics::Model* __fastcall CreateRuntimeModel(Graphics::IModelWorld* world, void*,
        uint32_t instance, uint32_t group, int options)
    {
        auto* model = createRuntimeModel(world, instance, group, options);

        // Expanded previews bind their own opacity after the native load returns
        if (!loadingPreview && model)
        {
            auto builder = ReadBuilderOpacity(nullptr, *model, instance, group);
            if (group == spaceStageUfoGroup && builder)
                ModAPI::Log("CreaturePartOpacity: bound Space Stage ship %08X with %u saved parts",
                    instance, static_cast<unsigned>(builder->parts.size()));
            if (builder)
            {
                // Lower builder LODs can weld triangles from different saved parts
                world->SetLOD(model, 0);
                auto opacity = std::make_shared<RuntimeOpacity>();
                opacity->builder = std::move(builder);
                const std::lock_guard lock(runtimeOpacityMutex);
                runtimeOpacity.insert_or_assign(model, RuntimeBinding{std::move(opacity)});
            }
        }
        return model;
    }

    void BindRuntimeCreature(Anim::AnimatedCreature* actor, const ResourceKey& key,
        const Editors::cCreatureDataResource* baked = nullptr)
    {
        if (loadingPreview || !actor)
            return;

        if (auto creature = ReadAnimatedOpacity(key, *actor, baked))
        {
            // Simplified creature meshes can join distinct shells or change their face count
            if (NeedsBakedDetailShells(*creature))
                actor->GetModelWorld()->SetLOD(actor->GetModel(), 0);

            auto opacity = std::make_shared<RuntimeOpacity>();
            opacity->creature = std::move(creature);
            const std::lock_guard lock(runtimeOpacityMutex);
            // The skin and its attachments need the same actor opacity data
            for (const auto& [attachment, level] : opacity->creature->attachments)
                runtimeOpacity.insert_or_assign(attachment, RuntimeBinding{opacity, true});
            runtimeOpacity.insert_or_assign(opacity->creature->skin, RuntimeBinding{opacity});
        }
    }

    Anim::AnimatedCreature* __fastcall LoadRuntimeCreature(void* world, void*, const ResourceKey& key,
        int lod, const Math::Vector3& position, const Math::Quaternion& orientation, bool cache)
    {
        auto* actor = loadRuntimeCreature(world, key, lod, position, orientation, cache);
        BindRuntimeCreature(actor, key);
        return actor;
    }

    // Some game paths already have the bake and can bind opacity without loading it again
    Anim::AnimatedCreature* __fastcall LoadRuntimeBakedCreature(void* world, void*,
        Editors::cCreatureDataResource* const* data, int lod, const Math::Vector3& position,
        const Math::Quaternion& orientation, bool cache)
    {
        auto* actor = loadRuntimeBakedCreature(world, data, lod, position, orientation, cache);
        if (data && *data)
            BindRuntimeCreature(actor, (*data)->GetResourceKey(), *data);
        return actor;
    }

    void __fastcall DeleteRuntimeModel(Graphics::IModelWorld* world, void*, Graphics::Model* model, bool pooled)
    {
        {
            const std::lock_guard lock(runtimeOpacityMutex);
            const auto entry = runtimeOpacity.find(model);
            if (entry != runtimeOpacity.end())
            {
                if (!entry->second.attachment && entry->second.opacity->creature)
                {
                    // The same attachment pointer may now belong to another actor
                    const auto& opacity = entry->second.opacity;
                    for (const auto& [attachment, level] : opacity->creature->attachments)
                    {
                        const auto attached = runtimeOpacity.find(attachment);
                        if (attached != runtimeOpacity.end() && attached->second.opacity == opacity)
                            runtimeOpacity.erase(attached);
                    }
                }
                runtimeOpacity.erase(entry);
            }
        }
        deleteRuntimeModel(world, model, pooled);
    }

    void ClearRuntimeOpacity()
    {
        const std::lock_guard lock(runtimeOpacityMutex);
        runtimeOpacity.clear();
    }

    void __fastcall UnloadPreview(void* owner, void*)
    {
        previewOpacities.erase(owner);
        if (builderPreviewOpacity && builderPreviewOpacity->owner == owner)
            builderPreviewOpacity.reset();
        unloadPreview(owner);
    }
}
