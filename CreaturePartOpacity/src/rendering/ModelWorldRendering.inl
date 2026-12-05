#pragma once

#include "../editor/EditorParts.inl"
#include "ScopedDrawValue.h"

namespace
{
    struct WorldOpacityDraw
    {
        PreviewOpacity* preview;
        BuilderPreviewOpacity* builder;
        WorldDrawScope* scope;
        bool shadow;
        bool captureSeaPreview;
    };

    template<class Draw>
    void DrawWithWorldOpacity(const WorldOpacityDraw& context, Draw&& draw)
    {
        // Make the world's opacity state available to DrawEditorModelList and the mesh hooks during the native draw
        const ScopedDrawValue activePreview(previewDraw, context.preview);
        const ScopedDrawValue activeBuilder(builderPreviewDraw, context.builder);
        const ScopedDrawValue activeWorld(worldDrawScope, context.scope);
        const ScopedDrawValue shadowPass(drawingOpacityShadow, context.shadow);
        std::optional<ScopedDrawValue<bool>> seaCapture;
        if (auto* seaPreview = seaPreviewDraw)
            seaCapture.emplace(seaPreview->capturing, context.captureSeaPreview);

        draw();
    }

    void DrawSeaEditorParts(int, int, App::cViewer** viewers, Graphics::RenderStatistics& statistics)
    {
        auto& sea = seaEditorDraw;
        if (!sea.layer || sea.model != editedModel || sea.levels.empty())
            return;

        // Replay the creation draw in the main viewer after water and before editor overlays
        auto* world = reinterpret_cast<unsigned char*>(sea.layer) - sizeof(void*);
        WorldDrawScope replayScope{world, false, {}};
        {
            const ScopedDrawValue activeWorld(worldDrawScope, &replayScope);
            sea.replaying = true;
            constexpr int render = Graphics::IModelWorld::kBuildDrawLists |
                Graphics::IModelWorld::kSetState | Graphics::IModelWorld::kDrawOpaque | Graphics::IModelWorld::kDrawAlpha;
            drawModelWorld(sea.layer, render, seaEditorCreationLayer, viewers, statistics);
            sea.replaying = false;
        }
        for (auto& parts : sea.parts)
            parts.clear();
        sea.levels.clear();
    }

    void ClearSeaEditorLayer()
    {
        if (seaEditorLayer && Graphics::IRenderer::Get() &&
            Renderer.Layer(seaEditorLayerIndex) == seaEditorLayer.get())
            Renderer.UnregisterLayer(seaEditorLayerIndex);
        seaEditorLayer.reset();
        seaEditorLayerIndex = -1;
        seaEditorDraw = {};
    }

    void UpdateSeaEditorLayer()
    {
        auto* renderer = Graphics::IRenderer::Get();
        if (!renderer || (seaEditorLayer && renderer->Layer(seaEditorLayerIndex) == seaEditorLayer.get()))
            return;
        // Paint can remove the overlay, so use a slot after water and before the usual overlay pass
        for (int index : {25, 24, 23})
        {
            if (renderer->Layer(index))
                continue;
            if (!seaEditorLayer)
                seaEditorLayer = new Graphics::LambdaLayer(DrawSeaEditorParts);
            renderer->RegisterLayer(seaEditorLayer.get(), index);
            seaEditorLayerIndex = index;
            return;
        }
    }

    void __fastcall DrawEditorModelWorld(Graphics::ILayer* layer, void*, int flags, int layerIndex,
        App::cViewer** viewers, Graphics::RenderStatistics& statistics)
    {
        auto* editor = !HasOpacityEdits() ? nullptr : Editors::GetEditor();
        // The model world's ILayer is the second interface on this executable
        void* world = reinterpret_cast<unsigned char*>(layer) - sizeof(void*);

        // The low byte selects the draw pass while the upper bits control drawing options
        const auto pass = flags & 0xFF;
        auto* builderPreview = builderPreviewOpacity && builderPreviewOpacity->world == world && pass <= 1
            ? &*builderPreviewOpacity : nullptr;
        const bool captureSeaPreview = seaPreviewDraw && builderPreview && builderPreview->sea && pass == 0 &&
            viewers && !(flags & Graphics::IModelWorld::kForceOpaque);

        // Keep the viewer and layer so the faded hull can be drawn after the water
        if (captureSeaPreview)
        {
            seaPreviewDraw->layer = layer;
            seaPreviewDraw->layerIndex = layerIndex;
            seaPreviewDraw->model = builderPreview->model;
            std::copy_n(viewers, seaPreviewDraw->viewers.size(), seaPreviewDraw->viewers.begin());
        }

        // Use the preview opacity only in the world that owns the preview
        const auto previewEntry = std::find_if(previewOpacities.begin(), previewOpacities.end(), [world](const auto& entry) {
            return entry.second.world == world;
        });
        auto* preview = previewEntry == previewOpacities.end() ? nullptr : &previewEntry->second;
        auto* actor = editor && editor->IsActive() && editor->GetEditorModel() == editedModel
            ? GetEditorActor(*editor) : nullptr;
        const bool isEditorWorld = editor && editor->IsActive() && editor->GetEditorModel() == editedModel &&
            (editor->mpMainModelWorld.get() == world || (actor && actor->GetModelWorld() == world));
        const bool isSeaEditorWorld = isEditorWorld && editor->mpMainModelWorld.get() == world &&
            IsSeaVehicleEditor(editedModel->mModelType);
        const bool seaEditorColorPass = isSeaEditorWorld && pass == 0 &&
            layerIndex == seaEditorCreationLayer && seaEditorLayer && Graphics::IRenderer::Get() &&
            Renderer.Layer(seaEditorLayerIndex) == seaEditorLayer.get();
        auto& sea = seaEditorDraw;
        if (seaEditorColorPass)
        {
            sea.layer = layer;
            sea.model = editedModel;
            for (auto& parts : sea.parts)
                parts.clear();
            sea.levels.clear();
        }

        // Pass 4 draws the offscreen creation card using a separate actor
        constexpr int thumbnailPass = 4;
        std::optional<PreviewOpacity> thumbnail;
        if (pass == thumbnailPass && isEditorWorld)
        {
            thumbnail = BuildThumbnailOpacity(*editor, world);
            if (thumbnail)
                preview = &*thumbnail;
        }
        const bool build = isEditorWorld && editor->IsMode(Editors::Mode::BuildMode);

        if (pass <= 1 && isEditorWorld && actor && actor->GetModelWorld() == world)
        {
            const bool testDrive = editor->IsMode(Editors::Mode::PlayMode);
            if (testDrive)
                testDriveActor = {actor->p_cid, actor->GetModel()};

            // Paint can reuse the Test Drive actor so its attachments still need the baked part map
            // If only the torso fades check the baked attachment IDs
            const bool reusedTestDriveActor = editor->IsMode(Editors::Mode::PaintMode) && testDriveActor.Matches(actor);

            // Space stage captain outfitter can show an animated actor OUTSIDE these editor modes
            const bool captainOutfitter = editedModel->mModelType == kAdventurerCreature;
            if (build || testDrive || editor->field_38C || reusedTestDriveActor || captainOutfitter)
            {
                if (auto* animated = GetEditorAnimationOpacity(*editor, *actor))
                    preview = animated;
            }
        }
        if (!preview && !isEditorWorld && !previewDraw && !builderPreview && !builderPreviewDraw)
        {
            drawModelWorld(layer, flags, layerIndex, viewers, statistics);
            return;
        }

        WorldDrawScope scope{world, build && !thumbnail, {}};
        scope.deferSeaParts = seaEditorColorPass;
        // The Captain Outfitter can draw floor materials in the alpha list
        scope.deferOutfitterSkin = isEditorWorld && editedModel->mModelType == kAdventurerCreature &&
            pass == 0 && !(flags & Graphics::IModelWorld::kForceOpaque);
        const bool tracksOpacity = preview || builderPreview || isEditorWorld;

        // The color and thumbnail passes can reorder models while the shadow pass has its own filtering
        const WorldOpacityDraw context{
            pass <= 1 || thumbnail ? preview : nullptr,
            builderPreview,
            ((tracksOpacity && pass == 0) || thumbnail) ? &scope : nullptr,
            tracksOpacity && pass == 1,
            captureSeaPreview,
        };
        DrawWithWorldOpacity(context, [&] {
            drawModelWorld(layer, flags, layerIndex, viewers, statistics);
        });
    }

    void __fastcall DrawPreviewScene(void* owner, void*, uintptr_t arg1, uintptr_t arg2,
        uintptr_t arg3, uintptr_t arg4, uintptr_t arg5)
    {
        if (!builderPreviewOpacity || !builderPreviewOpacity->sea)
        {
            drawPreviewScene(owner, arg1, arg2, arg3, arg4, arg5);
            return;
        }
        SeaPreviewDraw frame;
        const ScopedDrawValue activeSeaPreview(seaPreviewDraw, &frame);
        drawPreviewScene(owner, arg1, arg2, arg3, arg4, arg5);
        if (frame.hasFadedParts && frame.creation && builderPreviewOpacity &&
            frame.model == builderPreviewOpacity->model)
        {
            // The faded hull needs to draw after the preview scene has finished drawing water
            const ScopedDrawValue activeBuilder(builderPreviewDraw, &*builderPreviewOpacity);
            frame.replaying = true;
            Graphics::RenderStatistics statistics{};
            constexpr int render = Graphics::IModelWorld::kBuildDrawLists | Graphics::IModelWorld::kSetState |
                Graphics::IModelWorld::kDrawOpaque | Graphics::IModelWorld::kDrawAlpha;
            drawModelWorld(frame.layer, render, frame.layerIndex, frame.viewers.data(), statistics);
        }
    }

    // Without this depth pass, teeth and tongues can show through faded skin
    void DrawFadedModels(void* world, int alpha, ModelDrawList& list, int flags, void* renderState,
        App::cViewer* viewer, const AttachmentOpacities& attachments)
    {
        if (worldDrawScope && worldDrawScope->world == world && worldDrawScope->deferSeaParts)
        {
            auto& pending = seaEditorDraw.parts[alpha != 0];
            for (auto* entry = list.first; entry != list.last; ++entry)
            {
                const int level = attachments.find(entry->model)->second;
                if (level == 0)
                    continue;
                pending.push_back(*entry);
                seaEditorDraw.levels.try_emplace(entry->model, level);
            }
            return;
        }
        // The native renderer resets its model count on each invocation
        const auto countOffset = alpha ? editorTargets.world.alphaModelCount : editorTargets.world.opaqueModelCount;
        auto* worldBytes = static_cast<unsigned char*>(world);
        auto& count = *reinterpret_cast<unsigned*>(worldBytes + countOffset);
        unsigned totalCount = count;
        const bool wasDrawingFaded = drawingFadedModels;
        drawingFadedModels = true;
        const bool isColorPass = worldDrawScope && worldDrawScope->world == world && viewer;
        if (isColorPass)
        {
            // The depth pass keeps each part from blending with itself
            // Draw the far parts first so their color still shows through the ones in front
            const auto camera = viewer->GetViewTransform().GetOffset();
            const auto distanceSquared = [camera](const ModelDrawEntry& entry)
            {
                const auto offset = entry.model->GetTransform().GetOffset() - camera;
                return offset.x * offset.x + offset.y * offset.y + offset.z * offset.z;
            };
            std::stable_sort(list.first, list.last, [&](const auto& a, const auto& b)
            {
                return distanceSquared(a) > distanceSquared(b);
            });
            auto& triangles = *reinterpret_cast<unsigned*>(worldBytes + editorTargets.world.triangleCount);
            const auto previousPass = surfacePass;
            const bool previousDepthFailure = surfaceDepthFailed;
            for (auto* entry = list.first; entry != list.last; ++entry)
            {
                const int level = attachments.find(entry->model)->second;
                if (level == 0)
                    continue;
                const auto previousOpacity = currentOpacity;
                currentOpacity = level;
                ModelDrawList model{entry, entry + 1, entry + 1};
                const auto previousTriangles = triangles;
                surfaceDepthFailed = false;
                surfacePass = SurfacePass::Depth;
                drawModelList(world, alpha, &model, flags, renderState, viewer);

                // Count the model's triangles once even though it draws depth and color separately
                triangles = previousTriangles;
                surfacePass = surfaceDepthFailed ? SurfacePass::None : SurfacePass::Color;
                drawModelList(world, alpha, &model, flags, renderState, viewer);
                totalCount += count;
                currentOpacity = previousOpacity;
            }
            surfacePass = previousPass;
            surfaceDepthFailed = previousDepthFailure;
        }
        else
        {
            drawModelList(world, alpha, &list, flags, renderState, viewer);
            totalCount += count;
        }
        drawingFadedModels = wasDrawingFaded;
        count = totalCount;
    }

    // The opaque list can hold faded attachments and Captain Outfitter skin until the alpha list draws its scenery
    void DrawModelListWithOpacity(void* world, int alpha, ModelDrawList* models,
        int flags, void* renderState, App::cViewer* viewer, WorldDrawScope* scope)
    {
        const auto draw = [&](ModelDrawList* list, int alphaList)
        {
            const ScopedDrawValue identifiedModels(
                drawingIdentifiedModels, drawingIdentifiedModels || scope || drawingOpacityShadow);
            drawModelList(world, alphaList, list, flags, renderState, viewer);
        };

        const auto drawSkin = [&](ModelDrawEntry* first, ModelDrawEntry* last, int alphaList)
        {
            const auto offset = alphaList ? editorTargets.world.alphaModelCount : editorTargets.world.opaqueModelCount;
            auto& count = *reinterpret_cast<unsigned*>(static_cast<unsigned char*>(world) + offset);
            const auto sceneCount = count;
            ModelDrawList skin{first, last, last};
            {
                const ScopedDrawValue previewSkin(drawingPreviewSkin, previewDraw != nullptr);
                draw(&skin, alphaList);
            }
            // The native draw resets the count, so add the earlier draws back in
            count += sceneCount;
        };

        const auto drawDeferredSkin = [&]
        {
            if (alpha && scope && !scope->deferredSkin.empty())
            {
                auto& entries = scope->deferredSkin;

                // Replay the skin after alpha scenery but keep its native draw and count in the opaque list
                drawSkin(entries.data(), entries.data() + entries.size(), 0);
                entries.clear();
            }
        };

        const auto drawDeferredAttachments = [&]
        {
            if (alpha && scope && !scope->deferredAttachments.empty())
            {
                auto& entries = scope->deferredAttachments;
                ModelDrawList list{entries.data(), entries.data() + entries.size(), entries.data() + entries.size()};
                const auto& attachments = scope->attachments ? *scope->attachments : previewDraw->attachments;

                // These attachments came from the opaque list so replay them with the opaque draw and count
                DrawFadedModels(world, 0, list, flags, renderState, viewer, attachments);
                entries.clear();
            }
        };

        auto* editor = !HasOpacityEdits() ? nullptr : Editors::GetEditor();
        if ((!previewDraw && (!editor || !editor->IsActive() || editor->GetEditorModel() != editedModel)) ||
            (!scope && !drawingOpacityShadow) || models->first == models->last)
        {
            draw(models, alpha);
            drawDeferredSkin();
            drawDeferredAttachments();
            return;
        }

        std::optional<AttachmentOpacities> shadowAttachments;
        auto& editorAttachments = scope ? scope->attachments : shadowAttachments;
        const bool editorActor = editor && editorAnimationOpacity.opacity &&
            previewDraw == &*editorAnimationOpacity.opacity;
        auto* actor = previewDraw ? nullptr : GetEditorActor(*editor);

        if ((!previewDraw || editorActor) && !editorAttachments)
        {
            editorAttachments.emplace(BuildAttachmentOpacities(*editor, actor));
            if (editorActor && previewDraw->animation->field_2C0)
            {
                const auto& models = previewDraw->animation->field_2C0->models;

                // Prefer the actor's attachment table because Spore can reuse an editable model for a different part
                for (size_t i = 0; i < models.size(); ++i)
                {
                    const auto* model = models[i].pModel.get();
                    if (!model || model == previewDraw->skin)
                        continue;
                    const auto& levels = previewDraw->editorAttachmentLevels;
                    if (i < levels.size() && levels[i] < fullOpacity)
                        editorAttachments->insert_or_assign(model, levels[i]);
                    else
                        editorAttachments->erase(model);
                }
            }
        }

        const auto& attachments = editorAttachments ? *editorAttachments : previewDraw->attachments;
        const auto isFaded = [&attachments](const ModelDrawEntry& entry)
        {
            return attachments.find(entry.model) != attachments.end();
        };

        const auto* animatedSkin = previewDraw ? previewDraw->skin :
            !alpha && scope && actor && HasSkinOpacity() ? actor->GetModel() : nullptr;
        const auto isAnimatedSkin = [animatedSkin](const ModelDrawEntry& entry)
        {
            return animatedSkin && entry.model && static_cast<Graphics::Model*>(entry.model) == animatedSkin;
        };

        if (std::none_of(models->first, models->last, [&](const auto& entry)
            { return isFaded(entry) || isAnimatedSkin(entry); }))
        {
            draw(models, alpha);
            drawDeferredSkin();
            drawDeferredAttachments();
            return;
        }

        // Draw scenery first because spore can sort the animated skin ahead of the ground
        // Separate scenery, animated skin and faded attachments so each can draw in order
        std::vector<ModelDrawEntry> ordered(models->first, models->last);
        auto* first = ordered.data();
        auto* last = first + ordered.size();
        auto* fadedStart = std::stable_partition(first, last, [&](const auto& entry) { return !isFaded(entry); });
        auto* skinStart = std::stable_partition(first, fadedStart,
            [&](const auto& entry) { return !isAnimatedSkin(entry); });

        ModelDrawList solid{first, skinStart, skinStart};
        draw(&solid, alpha);
        drawDeferredSkin();

        const auto hasLaterAlpha = [&]
        {
            if (alpha || !scope || !(flags & Graphics::IModelWorld::kDrawAlpha))
                return false;
            const auto& alphaModels = *reinterpret_cast<const ModelDrawList*>(
                static_cast<const unsigned char*>(world) + editorTargets.world.alphaModelList);
            return alphaModels.first != alphaModels.last;
        };

        if (skinStart != fadedStart)
        {
            // The Captain Outfitter can still have floor materials in the alpha list
            if (scope && scope->deferOutfitterSkin && hasLaterAlpha())
                scope->deferredSkin.assign(skinStart, fadedStart);
            else
                drawSkin(skinStart, fadedStart, alpha);
        }
        drawDeferredAttachments();
        if (fadedStart == last || drawingOpacityShadow)
            return;

        ModelDrawList faded{fadedStart, last, last};

        // Build Mode can draw the body in the alpha list so hold opaque list attachments until then
        if (hasLaterAlpha())
            scope->deferredAttachments.assign(fadedStart, last);
        else
            DrawFadedModels(world, alpha, faded, flags, renderState, viewer, attachments);
    }

    bool DrawBuilderPreviewList(WorldDrawScope& scope, int alpha, ModelDrawList& models,
        int flags, void* renderState, App::cViewer* viewer)
    {
        auto* world = scope.world;
        const auto isBuilderModel = [](const ModelDrawEntry& entry)
        {
            return static_cast<Graphics::Model*>(entry.model) == builderPreviewDraw->model;
        };
        const auto creation = std::find_if(models.first, models.last, isBuilderModel);
        const bool hasCreation = creation != models.last;
        if (!hasCreation && !(alpha && scope.deferredBuilder))
            return false;

        // Draw the backdrop first so the creation's depth pass cannot hide it
        if (hasCreation)
        {
            std::vector<ModelDrawEntry> scenery;
            scenery.reserve(models.last - models.first - 1);
            std::copy_if(models.first, models.last, std::back_inserter(scenery),
                [&](const auto& entry) { return !isBuilderModel(entry); });
            auto* first = scenery.data();
            auto* last = scenery.empty() ? first : first + scenery.size();
            ModelDrawList scene{first, last, last};
            drawModelList(world, alpha, &scene, flags, renderState, viewer);
        }
        else
            drawModelList(world, alpha, &models, flags, renderState, viewer);

        const auto drawCreation = [&](ModelDrawEntry& entry, int alphaList)
        {
            if (seaPreviewDraw && seaPreviewDraw->capturing)
            {
                seaPreviewDraw->creation = entry;
                seaPreviewDraw->alphaList = alphaList;
            }
            const auto offset = alphaList ? editorTargets.world.alphaModelCount : editorTargets.world.opaqueModelCount;
            auto& count = *reinterpret_cast<unsigned*>(static_cast<unsigned char*>(world) + offset);
            const auto previousCount = count;
            ModelDrawList list{&entry, &entry + 1, &entry + 1};
            drawModelList(world, alphaList, &list, flags, renderState, viewer);
            count += previousCount;
        };

        // Draw a creation held back from the opaque list once the alpha scenery is ready
        if (alpha && scope.deferredBuilder)
        {
            drawCreation(*scope.deferredBuilder, 0);
            scope.deferredBuilder.reset();
        }
        if (hasCreation)
        {
            // Hold the creation back only if a later alpha list has scenery to draw
            const auto& alphaModels = *reinterpret_cast<const ModelDrawList*>(
                static_cast<unsigned char*>(world) + editorTargets.world.alphaModelList);
            if (!alpha && (flags & Graphics::IModelWorld::kDrawAlpha) && alphaModels.first != alphaModels.last)
                scope.deferredBuilder = *creation;
            else
                drawCreation(*creation, alpha);
        }
        return true;
    }

    bool DrawRuntimeModels(void* world, int alpha, ModelDrawList& models, int flags,
        void* renderState, App::cViewer* viewer)
    {
        struct Entry { ModelDrawEntry draw; RuntimeBinding binding; };
        std::vector<Entry> faded;
        std::vector<ModelDrawEntry> scene;
        {
            // Copy the bindings under the lock and draw after releasing it
            const std::lock_guard lock(runtimeOpacityMutex);
            if (runtimeOpacity.empty())
                return false;
            for (auto* entry = models.first; entry != models.last; ++entry)
            {
                const auto binding = runtimeOpacity.find(static_cast<const Graphics::Model*>(entry->model));
                if (binding != runtimeOpacity.end())
                    faded.push_back({*entry, binding->second});
            }
            if (faded.empty())
                return false;
            scene.reserve(models.last - models.first - faded.size());
            for (auto* entry = models.first; entry != models.last; ++entry)
                if (!runtimeOpacity.count(static_cast<const Graphics::Model*>(entry->model)))
                    scene.push_back(*entry);
        }

        auto* first = scene.data();
        auto* last = scene.empty() ? first : first + scene.size();
        ModelDrawList scenery{first, last, last};
        drawModelList(world, alpha, &scenery, flags, renderState, viewer);

        // Blend live creations back to front so nearer fades include farther ones
        if (viewer && faded.size() > 1)
        {
            const auto camera = viewer->GetViewTransform().GetOffset();
            const auto distanceSquared = [&](const Entry& item)
            {
                const auto d = item.draw.model->GetTransform().GetOffset() - camera;
                return d.x * d.x + d.y * d.y + d.z * d.z;
            };
            std::stable_sort(faded.begin(), faded.end(), [&](const Entry& a, const Entry& b)
            {
                return distanceSquared(a) > distanceSquared(b);
            });
        }

        const auto countOffset = alpha ? editorTargets.world.alphaModelCount : editorTargets.world.opaqueModelCount;
        auto& count = *reinterpret_cast<unsigned*>(static_cast<unsigned char*>(world) + countOffset);
        WorldDrawScope scope{world, false, {}};
        const ScopedDrawValue activeWorld(worldDrawScope, &scope);
        for (auto& entry : faded)
        {
            auto& opacity = *entry.binding.opacity;
            ModelDrawList list{&entry.draw, &entry.draw + 1, &entry.draw + 1};
            if (entry.binding.attachment)
            {
                DrawFadedModels(world, alpha, list, flags, renderState, viewer, opacity.creature->attachments);
                continue;
            }
            const auto previousCount = count;
            {
                const ScopedDrawValue activePreview(previewDraw, opacity.creature ? &*opacity.creature : nullptr);
                const ScopedDrawValue previewSkin(drawingPreviewSkin, opacity.creature.has_value());
                const ScopedDrawValue activeBuilder(builderPreviewDraw, opacity.builder ? &*opacity.builder : nullptr);
                drawModelList(world, alpha, &list, flags, renderState, viewer);
            }
            count += previousCount;
        }
        return true;
    }

    void __fastcall DrawEditorModelList(void* world, void*, int alpha, ModelDrawList* models,
        int flags, void* renderState, App::cViewer* viewer)
    {
        auto* scope = worldDrawScope && worldDrawScope->world == world ? worldDrawScope : nullptr;
        if (!scope && !builderPreviewDraw && !previewDraw && viewer && viewer->renderType == App::kRenderTypeDefault &&
            !(flags & Graphics::IModelWorld::kForceOpaque) &&
            DrawRuntimeModels(world, alpha, *models, flags, renderState, viewer))
            return;

        // The water has drawn so replay only the saved preview creation
        if (seaPreviewDraw && seaPreviewDraw->replaying && builderPreviewDraw && builderPreviewDraw->world == world)
        {
            if (seaPreviewDraw->creation)
            {
                auto entry = *seaPreviewDraw->creation;
                seaPreviewDraw->creation.reset();
                ModelDrawList list{&entry, &entry + 1, &entry + 1};
                drawModelList(world, seaPreviewDraw->alphaList, &list, flags, renderState, viewer);
            }
            return;
        }

        // The editor's late layer replays the saved hull entries using their original list type
        if (seaEditorDraw.replaying && scope)
        {
            auto& sea = seaEditorDraw;
            for (size_t i = 0; i < sea.parts.size(); ++i)
            {
                auto& parts = sea.parts[i];
                if (parts.empty())
                    continue;
                ModelDrawList list{parts.data(), parts.data() + parts.size(), parts.data() + parts.size()};
                DrawFadedModels(world, static_cast<int>(i), list, flags, renderState, viewer, sea.levels);
                parts.clear();
            }
            return;
        }

        // Builder previews can hold the creation until the alpha list in DrawBuilderPreviewList
        if (builderPreviewDraw && scope && !(flags & Graphics::IModelWorld::kForceOpaque) &&
            DrawBuilderPreviewList(*scope, alpha, *models, flags, renderState, viewer))
            return;

        if (alpha && scope && scope->drawHandlesLast && models->first != models->last)
        {
            const auto handleGroups = {Graphics::ModelGroups::DeformHandle, Graphics::ModelGroups::DeformHandleOverdraw,
                Graphics::ModelGroups::RotationRing, Graphics::ModelGroups::RotationBall};
                
            // Model groups occupy two 32 bit masks so split each bit index into a word and an offset
            uint32_t handleFlags[2]{};
            for (const auto group : handleGroups)
            {
                const auto bit = static_cast<unsigned>(ModelManager.GetGroupFlag(static_cast<uint32_t>(group)));
                if (bit < 64)
                    handleFlags[bit / 32] |= 1u << (bit % 32);
            }
            const auto isHandle = [&](const ModelDrawEntry& entry)
            {
                return entry.model && ((entry.model->mGroupFlags[0] & handleFlags[0]) ||
                    (entry.model->mGroupFlags[1] & handleFlags[1]));
            };
            if (std::any_of(models->first, models->last, isHandle))
            {
                // Composite here, before native overlays test depth
                std::vector<ModelDrawEntry> ordered(models->first, models->last);
                auto* first = ordered.data();
                auto* last = first + ordered.size();
                auto* handleStart = std::stable_partition(first, last,
                    [&](const auto& entry) { return !isHandle(entry); });
                ModelDrawList scene{first, handleStart, handleStart};
                DrawModelListWithOpacity(world, alpha, &scene, flags, renderState, viewer, scope);

                auto& count = *reinterpret_cast<unsigned*>(static_cast<unsigned char*>(world) + editorTargets.world.alphaModelCount);
                const auto sceneCount = count;
                ModelDrawList handles{handleStart, last, last};
                {
                    const ScopedDrawValue identifiedModels(drawingIdentifiedModels, true);
                    drawModelList(world, alpha, &handles, flags, renderState, viewer);
                }
                count += sceneCount;
                return;
            }
        }

        // DrawModelListWithOpacity draws the scenery now and queues skin or attachments that need the alpha list
        DrawModelListWithOpacity(world, alpha, models, flags, renderState, viewer, scope);
    }
}
