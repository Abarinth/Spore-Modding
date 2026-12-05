#pragma once

#include "../OpacityState.inl"

namespace
{
    int GetPartOpacity(const Editors::EditorRigblock* part)
    {
        for (const auto& entry : editedParts)
            if (entry.part.get() == part)
                return entry.level;
        return fullOpacity;
    }

    bool SetEditorOpacity(Editors::EditorModel& model, Editors::EditorRigblock* part, int level)
    {
        // Keep the torso separate and drop any part that goes back to 100%
        if (!part)
        {
            if (torsoOpacity == level)
                return false;
            torsoOpacity = level;
        }
        else
        {
            const auto entry = std::find_if(editedParts.begin(), editedParts.end(),
                [part](const auto& candidate) { return candidate.part.get() == part; });
            if ((entry == editedParts.end() ? fullOpacity : entry->level) == level)
                return false;
            if (entry == editedParts.end())
                editedParts.push_back({EditorRigblockPtr(part), level});
            else if (level == fullOpacity)
                editedParts.erase(entry);
            else
                entry->level = level;
        }
        
        // Mark the edit for saving and rebuild any cached opacity for the animated actor
        model.mChanged = true;
        editorAnimationOpacity = {};
        return true;
    }

    member_detour(CloneRigblock, Editors::EditorRigblock, Editors::EditorRigblock*(
        int, Editors::EditorRigblock*, void*, void*))
    {
        Editors::EditorRigblock* detoured(int mode, Editors::EditorRigblock* root,
            void* sourceParts, void* clonedParts)
        {
            auto* model = mpEditorModel;
            if (!model || model != editedModel)
                return original_function(this, mode, root, sourceParts, clonedParts);

            constexpr int mirror = 1;
            constexpr int duplicate = 2;
            if (mode == duplicate && this == root)
                mirroredCloneLevels.clear();

            int level = GetPartOpacity(this);
            int mirroredLevel = level;
            if (mode == duplicate && mpSymmetricRigblock)
                mirroredLevel = GetPartOpacity(mpSymmetricRigblock.get());
            if (mode == mirror)
            {
                const auto found = std::find_if(mirroredCloneLevels.begin(), mirroredCloneLevels.end(),
                    [this](const auto& entry) { return entry.part.get() == this; });
                if (found != mirroredCloneLevels.end())
                    level = found->level;
            }

            // Read the source opacity before the native clone
            auto* copy = original_function(this, mode, root, sourceParts, clonedParts);
            if (!copy || copy == this || model != editedModel)
                return copy;

            if (level != fullOpacity && GetPartOpacity(copy) == fullOpacity)
            {
                editedParts.push_back({EditorRigblockPtr(copy), level});
                editorAnimationOpacity = {};
            }

            // Spore creates the mirrored half from the dragged copy
            // Keep the original opposite level until the drag finishes, including 100%
            if (mode == duplicate && mirroredLevel != level)
                mirroredCloneLevels.push_back({EditorRigblockPtr(copy), mirroredLevel});
            return copy;
        }
    };

    bool IsVertebra(const Editors::EditorRigblock* part)
    {
        return part && part->mBooleanAttributes.test(Editors::kEditorRigblockModelIsVertebra);
    }

    bool IsProceduralLimb(const Editors::EditorRigblock* part)
    {
        return part && (part->mLimbType == Editors::kLimbTypeMuscle ||
            part->mLimbType == Editors::kLimbTypeTentacle);
    }

    bool IsRigblockLimb(const Editors::EditorRigblock* part)
    {
        return part && part->mLimbType == Editors::kLimbTypeRigblock;
    }

    bool IsLimb(const Editors::EditorRigblock* part)
    {
        return IsProceduralLimb(part) || IsRigblockLimb(part);
    }

    template <class Part>
    Part* LimbRoot(Part* part)
    {
        // Stop at a change in limb type so a foot or joined limb keeps its own opacity
        const auto isSameLimbKind = IsRigblockLimb(part) ? IsRigblockLimb : IsProceduralLimb;
        while (isSameLimbKind(part->mpParent.get()))
            part = part->mpParent.get();
        return part;
    }

    bool HasOpacityEdits()
    {
        return torsoOpacity != fullOpacity || !editedParts.empty();
    }

    bool IsCreatureEditor(uint32_t modelType)
    {
        switch (modelType)
        {
        case kCreature:
        case kTribeCreature:
        case kCivCreature:
        case kSpaceCreature:
        case kAdventurerCreature:
            return true;
        default:
            return false;
        }
    }

    bool IsBuilder(uint32_t modelType)
    {
        switch (modelType)
        {
        case kBuildingCityHall:
        case kBuildingEntertainment:
        case kBuildingIndustry:
        case kBuildingHouse:
        case kBuildingFarm:
        case kVehicleHarvester:
        case kVehicleMilitaryLand:
        case kVehicleMilitaryWater:
        case kVehicleMilitaryAir:
        case kVehicleCulturalLand:
        case kVehicleCulturalWater:
        case kVehicleCulturalAir:
        case kVehicleEconomicLand:
        case kVehicleEconomicWater:
        case kVehicleEconomicAir:
        case kVehicleColonyLand:
        case kVehicleColonyWater:
        case kVehicleColonyAir:
        case kVehicleUFO:
            return true;
        default:
            return false;
        }
    }

    bool IsSeaVehicleEditor(uint32_t modelType)
    {
        return modelType == kVehicleMilitaryWater || modelType == kVehicleCulturalWater ||
            modelType == kVehicleEconomicWater || modelType == kVehicleColonyWater;
    }

    bool SupportsOpacity(uint32_t modelType)
    {
        return IsCreatureEditor(modelType) || IsBuilder(modelType);
    }

    // The torso and soft limbs share the skin while rigid limbs draw as models
    bool HasSkinOpacity()
    {
        return torsoOpacity != fullOpacity || std::any_of(editedParts.begin(), editedParts.end(),
            [](const auto& entry) { return IsProceduralLimb(entry.part.get()); });
    }

    bool DrawsModel(const Graphics::cModelInstance* instance, const Graphics::Model* model)
    {
        if (!model)
            return false;
        const auto* internal = static_cast<const Graphics::cMWModelInternal*>(model);
        for (const auto& lod : internal->mMeshLods)
            if (lod.get() == instance)
                return true;
        return internal->mMeshLodHi.get() == instance;
    }

    bool ModelContainsMesh(const Graphics::Model* model, const RenderWare::Mesh* mesh)
    {
        if (!model)
            return false;
        const auto* internal = static_cast<const Graphics::cMWModelInternal*>(model);
        const auto contains = [mesh](const auto& instance)
        {
            return instance && std::find(instance->mMeshes.begin(), instance->mMeshes.end(), mesh)
                != instance->mMeshes.end();
        };
        return contains(internal->mMeshLodHi) ||
            std::any_of(std::begin(internal->mMeshLods), std::end(internal->mMeshLods), contains);
    }

    template <class Matches>
    int VisitModelPartOpacities(Matches matches, bool includeRigblockLimbs = true)
    {
        for (const auto& entry : editedParts)
        {
            const auto& part = *entry.part;
            if (IsProceduralLimb(&part) || (!includeRigblockLimbs && IsRigblockLimb(&part)))
                continue;
            if (matches(part, entry.level))
                return entry.level;
        }
        return fullOpacity;
    }

    template <class Matches>
    int FindUniquePartOpacity(Matches matches, bool includeRigblockLimbs = true)
    {
        return VisitModelPartOpacities([&](const auto& part, int)
        {
            if (!matches(part))
                return false;
            // Meshes and LOD instances can be shared by several attachments
            return std::none_of(editedModel->mRigblocks.begin(), editedModel->mRigblocks.end(),
                [&](const auto& other) { return other && other.get() != &part && matches(*other); });
        }, includeRigblockLimbs);
    }

    template <class Matches>
    int FindBuildPartOpacity(Matches matches)
    {
        return FindUniquePartOpacity([&](const auto& part)
        {
            return matches(part.mpModel.get()) || matches(part.field_14.get());
        });
    }

    Anim::AnimatedCreature* GetEditorActor(Editors::cEditor& editor)
    {
        auto* world = editor.GetAnimWorld();
        return world && editor.mCurrentCreatureID > 0
            ? world->GetAnimatedCreature(editor.mCurrentCreatureID) : nullptr;
    }

    int GetAnimatedPartIndex(Anim::AnimatedCreature& actor, const Editors::EditorRigblock& part);

    const Graphics::Model* FindAnimatedAttachment(Anim::AnimatedCreature* actor,
        const Editors::EditorRigblock& part)
    {
        if (!actor || !actor->p_cid || !actor->p_cid->field_2C0)
            return nullptr;

        const auto& animation = *actor->p_cid;
        const auto& models = animation.field_2C0->models;
        const int index = GetAnimatedPartIndex(*actor, part);
        if (index < 0 || static_cast<size_t>(index) >= models.size() || !models[index].pModel)
            return nullptr;

        // The attachment table uses creature data IDs while the animation blocks follow skeleton order
        for (const auto& animated : animation.blocks)
        {
            const auto* block = animated.pBlock;
            if (block && block->blockID == index && block->instanceID == part.mInstanceID &&
                block->groupID == part.mGroupID)
                return models[index].pModel.get();
        }
        return nullptr;
    }

    template <class Matches>
    int FindAnimatedPartOpacity(Editors::cEditor& editor, Matches matches, bool includeRigblockLimbs = true)
    {
        auto* actor = GetEditorActor(editor);
        if (!actor)
            return fullOpacity;
        return FindUniquePartOpacity([&](const auto& part)
        {
            return matches(FindAnimatedAttachment(actor, part));
        }, includeRigblockLimbs);
    }

    AttachmentOpacities BuildAttachmentOpacities(Editors::cEditor& editor, Anim::AnimatedCreature* actor)
    {
        AttachmentOpacities attachments;
        // Build mode can draw an editable part instead of the actor's attachment
        const bool hasEditableParts = editor.IsMode(Editors::Mode::BuildMode) ||
            IsBuilder(editedModel->mModelType);
        VisitModelPartOpacities([&](const auto& part, int level)
        {
            if (hasEditableParts)
            {
                if (part.mpModel)
                    attachments.try_emplace(part.mpModel.get(), level);
                if (part.field_14)
                    attachments.try_emplace(part.field_14.get(), level);
            }
            if (const auto* model = FindAnimatedAttachment(actor, part))
                attachments.try_emplace(model, level);
            return false;
        });
        return attachments;
    }

    std::optional<PreviewOpacity> BuildThumbnailOpacity(Editors::cEditor& editor, const void* world);
    PreviewOpacity* GetEditorAnimationOpacity(Editors::cEditor& editor, Anim::AnimatedCreature& actor);
}
