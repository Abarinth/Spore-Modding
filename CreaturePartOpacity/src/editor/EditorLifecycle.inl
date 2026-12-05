#pragma once

#include "OpacityBrush.inl"

namespace
{
    void ClearEditorOpacity(Editors::EditorModel* model)
    {
        // Clear the old model's state but keep pending opacity for the next model
        ClearSeaEditorLayer();
        CloseOpacityBrush();
        editorAnimationOpacity = {};
        testDriveActor = {};
        editedParts.clear();
        mirroredCloneLevels.clear();
        skinMeshes.clear();
        editSkin = {};
        bindSkin = {};
        paintSkinRegions = {};
        torsoOpacity = fullOpacity;
        captainOpacityLoaded = false;
        editedModel = model;
    }

    void RestoreLoadedOpacity(Editors::EditorModel& model)
    {
        if (!loadedOpacity || loadedOpacity->model != &model)
            return;
        const auto& levels = loadedOpacity->levels;
        // Spore can replace the rigblocks before we apply the pending opacity
        if (model.mRigblocks.empty() || model.mRigblocks.front().get() != loadedOpacity->firstPart ||
            model.mRigblocks.size() + 1 != levels.size())
        {
            loadedOpacity.reset();
            return;
        }

        // Saved opacity starts with the body and keeps the remaining values in rigblock order
        torsoOpacity = levels.front();
        captainOpacityLoaded = model.mModelType == kAdventurerCreature;
        editorAnimationOpacity = {};
        for (size_t i = 0; i < model.mRigblocks.size(); ++i)
        {
            const int level = levels[i + 1];
            if (level != fullOpacity)
                editedParts.push_back({model.mRigblocks[i], level});
        }
        loadedOpacity.reset();
    }

    member_detour(EditorKeyDown, Editors::cEditor, bool(int, KeyModifiers))
    {
        bool detoured(int key, KeyModifiers modifiers)
        {
            constexpr int decreaseOpacityKey = VK_DIVIDE;
            constexpr int increaseOpacityKey = VK_MULTIPLY;
            auto* model = GetEditorModel();
            if ((key != decreaseOpacityKey && key != increaseOpacityKey) ||
                !IsActive() || !IsMode(Editors::Mode::BuildMode) || !model ||
                !SupportsOpacity(model->mModelType))
                return original_function(this, key, modifiers);

            // Undo can load a new model before the next editor update
            if (model != editedModel)
                ClearEditorOpacity(model);
            RestoreLoadedOpacity(*model);

            const int step = key == increaseOpacityKey ? opacityKeyStep : -opacityKeyStep;
            auto* part = mpSelectedPart.get();
            // A torso selection can be a vertebra or field_E9 with no part selected
            if (IsCreatureEditor(model->mModelType) && (IsVertebra(part) || (!part && field_E9)))
            {
                const int level = std::clamp(torsoOpacity + step, 0, fullOpacity);
                if (SetEditorOpacity(*model, nullptr, level))
                    CommitEditHistory(false);
                return true;
            }

            if (!part)
            {
                // Builders can use the hovered part
                // Prefer a limb from the drag, hover or active handle
                if (IsBuilder(model->mModelType))
                    part = mpActivePart.get();
                for (auto* candidate : {mpMovingPart.get(), mpActivePart.get(),
                    mpActiveHandle ? mpActiveHandle->mpRigblock : nullptr})
                {
                    if (IsLimb(candidate))
                    {
                        part = candidate;
                        break;
                    }
                }
            }
            if (IsLimb(part))
                part = LimbRoot(part);

            // A stale selection can still refer to a part that the active model has replaced
            if (!part || (!part->mpModel && !part->field_14) || part->mpEditorModel != model ||
                std::none_of(model->mRigblocks.begin(), model->mRigblocks.end(),
                    [part](const auto& candidate) { return candidate.get() == part; }))
                return original_function(this, key, modifiers);

            const int level = std::clamp(GetPartOpacity(part) + step, 0, fullOpacity);
            bool changed = false;
            if (IsLimb(part))
            {
                for (const auto& segment : model->mRigblocks)
                    if (IsLimb(segment.get()) && LimbRoot(segment.get()) == part)
                        changed |= SetEditorOpacity(*model, segment.get(), level);
            }
            else
            {
                changed = SetEditorOpacity(*model, part, level);
            }

            // Commit after all the segments so one undo restores the whole limb
            if (changed)
                CommitEditHistory(false);
            return true;
        }
    };

    member_detour(EditorExit, Editors::cEditor, void())
    {
        void detoured()
        {
            if (editedModel && GetEditorModel() == editedModel)
                ClearEditorOpacity(nullptr);
            else if (opacityBrushEditor == this)
                CloseOpacityBrush();
            original_function(this);
        }
    };

    member_detour(EditorUpdate, Editors::cEditor, void(float, float))
    {
        void detoured(float delta1, float delta2)
        {
            original_function(this, delta1, delta2);
            auto* model = IsActive() ? GetEditorModel() : nullptr;
            if (model != editedModel)
                ClearEditorOpacity(model);
            if (model && IsSeaVehicleEditor(model->mModelType))
                UpdateSeaEditorLayer();

            const bool testDrive = IsMode(Editors::Mode::PlayMode);
            const bool build = IsMode(Editors::Mode::BuildMode);
            const bool creaturePaint = model && IsCreatureEditor(model->mModelType) && IsMode(Editors::Mode::PaintMode);
            auto* paintActor = creaturePaint ? GetEditorActor(*this) : nullptr;
            const bool reusedTestDriveActor = testDriveActor.Matches(paintActor);

            // Paint can reuse the Test Drive actor, or briefly have no actor while it rebuilds
            if (!testDrive && (!creaturePaint || (paintActor && !reusedTestDriveActor)))
                testDriveActor = {};

            if (editorAnimationOpacity.model && !field_38C && !build && !testDrive && !reusedTestDriveActor &&
                (!model || model->mModelType != kAdventurerCreature))
                editorAnimationOpacity = {};

            // The opposite side's opacity only needs to survive the current mirrored drag
            if (!mpMovingPart)
                mirroredCloneLevels.clear();
                
            if (model)
                RestoreLoadedOpacity(*model);
            UpdateOpacityBrush(*this);

            if (creaturePaint)
            {
                if (paintActor && paintActor->p_cid && paintActor->GetModel())
                    GetPaintSkinRegions(*paintActor);
            }
            else
            {
                // Test Drive can reuse the Paint actor with the same bone indices
                if (paintSkinRegions.creature && !testDrive)
                    paintSkinRegions = {};
                if (model && IsCreatureEditor(model->mModelType) && build)
                    UpdateBindSkin(*this);
            }

            if (editedParts.empty())
                return;

            // Remove opacity for deleted parts and rebuild the actor map on the next draw
            const auto removed = std::remove_if(editedParts.begin(), editedParts.end(), [model](const auto& entry)
            {
                return std::none_of(model->mRigblocks.begin(), model->mRigblocks.end(),
                    [&entry](const auto& part) { return part.get() == entry.part.get(); });
            });
            if (removed != editedParts.end())
            {
                editedParts.erase(removed, editedParts.end());
                editorAnimationOpacity = {};
            }
        }
    };
}
