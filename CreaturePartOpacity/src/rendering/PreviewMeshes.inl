#pragma once

#include "MeshDrawHooks.inl"
#include "ScopedDrawValue.h"

namespace
{
    std::vector<uint8_t> ReadPreviewModel(const ResourceKey& key);

    std::optional<ResourceKey> AttachmentSourceMesh(uint32_t instanceID, uint32_t groupID)
    {
        constexpr uint32_t modelMeshLOD0 = 0x00F9EFBB;
        PropertyListPtr properties;
        ResourceKey key;
        if (PropManager.GetPropertyList(instanceID, groupID, properties) &&
            App::Property::GetKey(properties.get(), modelMeshLOD0, key) &&
            key.typeID == RenderWare::RenderWareFile::TYPE)
            return key;
        return {};
    }

    std::vector<size_t> ReadNativeModelRegions(const PreviewOpacity& preview, size_t paletteSize,
        const Graphics::cModelInstance& instance)
    {
        const auto asset = preview.creationKey.instanceID;
        if (!asset || preview.attachmentSkin.empty())
            return {};
        const auto& model = static_cast<const Graphics::cMWModelInternal&>(*preview.skin);
        const auto lod = std::find_if(std::begin(model.mMeshLods), std::end(model.mMeshLods),
            [&](const auto& entry) { return entry.get() == &instance; });
        const bool highDetail = &instance == model.mMeshLodHi.get();
        ResourceKey key{};
        if (highDetail)
        {
            // The numbered lods exclude the high detail instance because it has its own baked resource group
            key = {asset, TypeIDs::gmdl, GroupIDs::CreatureModelsHQ};
        }
        else if (model.mpPropList && lod != std::end(model.mMeshLods))
        {
            constexpr uint32_t modelMeshLOD0 = 0x00F9EFBB;
            App::Property::GetKey(model.mpPropList.get(),
                modelMeshLOD0 + static_cast<uint32_t>(lod - std::begin(model.mMeshLods)), key);
        }
        if (key.typeID != TypeIDs::gmdl || key.instanceID != asset)
            return {};

        const auto palette = PreviewMeshGeometry::ReadBonePalette(ReadPreviewModel(key), paletteSize);
        const auto baseSize = preview.regions.size();
        // The actor also lists parts that have no joints in this model
        if (!palette.bodyCount || palette.bodyCount < baseSize - preview.mergedJointCount || palette.bodyCount > baseSize ||
            palette.attachments.size() > preview.attachmentSkin.size())
            return {};
        std::vector<size_t> regions(preview.regions.begin(), preview.regions.begin() + palette.bodyCount);
        struct AttachmentOwner { uint32_t part, mesh; size_t region; };
        std::vector<AttachmentOwner> remaining;
        remaining.reserve(preview.attachmentSkin.size());
        for (const auto& part : preview.attachmentSkin)
        {
            // Spore records the source mesh key when a rigblock borrows another part's mesh
            const auto mesh = AttachmentSourceMesh(part.instanceID, part.groupID);
            remaining.push_back({part.instanceID, mesh ? mesh->instanceID : part.instanceID, part.region});
        }
        for (const auto& attachment : palette.attachments)
        {
            const auto samePart = [&](const auto& owner)
                { return owner.part == attachment.instance || owner.mesh == attachment.instance; };
            const auto found = std::find_if(remaining.begin(), remaining.end(), samePart);
            if (found == remaining.end())
                return {};
            // Leave duplicate keys alone if their opacity differs
            if (std::any_of(std::next(found), remaining.end(), [&](const auto& other)
                { return samePart(other) && preview.levels[other.region] != preview.levels[found->region]; }))
                return {};
            regions.insert(regions.end(), attachment.count, found->region);
            remaining.erase(found);
        }
        return regions;
    }

    const std::vector<size_t>& PreviewRegions(PreviewOpacity& preview, size_t paletteSize,
        const Graphics::cModelInstance& instance)
    {
        // Cache by mesh instance and palette size because an actor can draw with several palettes
        const auto baseSize = preview.regions.size();
        const auto unmergedSize = baseSize - preview.mergedJointCount;
        // Baked details can drop more slots than an animated mouth adds
        // A smaller palette can still have attachment joints after the unmerged blocks
        if (paletteSize <= unmergedSize || (paletteSize <= baseSize && preview.attachmentSkin.empty()))
            return preview.regions;

        // Two instances can have the same palette size and different attachment order
        const auto meshKey = std::make_pair(reinterpret_cast<uintptr_t>(&instance), paletteSize);
        const auto [entry, inserted] = preview.extendedRegions.try_emplace(meshKey);
        auto& regions = entry->second;
        if (inserted)
        {
            regions = ReadNativeModelRegions(preview, paletteSize, instance);
            if (regions.empty())
            {
                // Keep known rigblock joints and leave unknown joints opaque when the palette cannot be read
                regions.assign(preview.regions.begin(), preview.regions.begin() + unmergedSize);
                regions.resize(paletteSize, preview.opaqueRegion);
            }
        }
        return regions;
    }

    std::vector<BuilderPreviewOpacity::Mesh> BuildBuilderMeshLayout(const Graphics::cModelInstance& instance,
        const std::vector<BuilderPreviewOpacity::Part>& parts)
    {
        std::vector<BuilderPreviewOpacity::Mesh> layout;
        const auto level = parts.front().level;
        if (std::all_of(parts.begin(), parts.end(), [level](const auto& part) { return part.level == level; }))
        {
            // Some buildings draw by material and uniform opacity needs no part boundary lookup
            for (const auto* mesh : instance.mMeshes)
            {
                if (!mesh || mesh->primitiveType != D3DPT_TRIANGLELIST || !mesh->triangleCount)
                    return {};
                layout.push_back({mesh, {{0, mesh->triangleCount, 0, level}}, true});
            }
            return layout;
        }

        // Match mixed opacity meshes to consecutive parts by triangle count
        size_t part = 0;
        const auto append = [&](size_t mesh, size_t firstPart, size_t endPart, UINT submeshSize = 0)
        {
            auto& entry = layout.emplace_back(BuilderPreviewOpacity::Mesh{instance.mMeshes[mesh], {}});
            UINT first = 0;
            for (auto i = firstPart; i < endPart; ++i)
            {
                const auto count = submeshSize ? submeshSize : parts[i].count;
                entry.spans.push_back({first, count, i, parts[i].level});
                first += count;
            }
        };
        for (size_t i = 0; i < instance.mMeshes.size() && part < parts.size();)
        {
            const auto* mesh = instance.mMeshes[i];
            if (!mesh || mesh->primitiveType != D3DPT_TRIANGLELIST || !mesh->triangleCount)
                return {};

            auto end = part;
            UINT count = 0;
            while (end < parts.size() && count < mesh->triangleCount)
                count += parts[end++].count;
            if (count == mesh->triangleCount)
            {
                append(i++, part, end);
                part = end;
                continue;
            }

            // High detail vehicles can split a pair of animated mirror parts by material
            const auto& source = parts[part].sourceMeshes;
            if (part + 1 >= parts.size() || parts[part].mirror != static_cast<int>(part + 1) ||
                parts[part + 1].mirror != static_cast<int>(part) || source.size() < 2 ||
                source != parts[part + 1].sourceMeshes || source.size() > instance.mMeshes.size() - i)
                return {};
            auto remaining = source;
            for (size_t endMesh = i + source.size(); i < endMesh; ++i)
            {
                const auto* split = instance.mMeshes[i];
                if (!split || split->primitiveType != D3DPT_TRIANGLELIST || split->triangleCount % 2)
                    return {};
                const auto size = split->triangleCount / 2;
                const auto section = std::find(remaining.begin(), remaining.end(), size);
                if (!size || section == remaining.end())
                    return {};
                remaining.erase(section);
                append(i, part, part + 2, size);
            }
            part += 2;
        }

        // Accept the layout only when every part and every draw was accounted for
        if (part != parts.size() || layout.size() != instance.mMeshes.size())
            return {};
        return layout;
    }

    std::vector<uint8_t> ReadPreviewModel(const ResourceKey& key)
    {
        // FindRecord can resolve a resource under a different key from the requested one
        auto recordKey = key;
        auto* database = ResourceManager.FindDatabase(key);
        if (!database)
            database = ResourceManager.FindRecord(key, &recordKey);
        Resource::IRecord* record = nullptr;
        if (!database || !database->OpenRecord(recordKey, &record) || !record)
            return {};
        std::vector<uint8_t> bytes;
        
        // Read the preview model stream into a byte array
        if (auto* stream = record->GetStream())
        {
            const auto size = stream->GetSize();
            if (size > 0 && size <= 16 * 1024 * 1024)
            {
                bytes.resize(size);
                size_t read = 0;
                while (read < bytes.size())
                {
                    const int chunk = stream->Read(bytes.data() + read, bytes.size() - read);
                    if (chunk <= 0 || static_cast<size_t>(chunk) > bytes.size() - read)
                        break;
                    read += chunk;
                }
                if (read != bytes.size())
                    bytes.clear();
            }
        }
        database->CloseRecord(record);
        return bytes;
    }

    std::vector<BuilderPreviewOpacity::Mesh> MatchBuilderMaterialGeometry(
        const Graphics::cModelInstance& instance, const BuilderPreviewOpacity& preview)
    {
        if (instance.mMeshes.size() <= 1)
            return {};
        const auto firstLevel = preview.parts.front().level;
        if (std::all_of(preview.parts.begin(), preview.parts.end(),
            [firstLevel](const auto& part) { return part.level == firstLevel; }))
            return {};

        // Click painting can split one part across draws in the separate material bake
        auto materialKey = preview.geometryKey;
        materialKey.groupID += 0xF00;
        const auto material = PreviewMeshGeometry::Read(ReadPreviewModel(materialKey));
        if (material.size() != instance.mMeshes.size())
            return {};
        for (size_t i = 0; i < material.size(); ++i)
        {
            const auto* mesh = instance.mMeshes[i];
            if (!mesh || mesh->primitiveType != D3DPT_TRIANGLELIST || mesh->triangleCount != material[i].size())
                return {};
        }

        // LOD0 retains the full face runs in part order before material batching
        const auto source = PreviewMeshGeometry::Read(ReadPreviewModel(preview.geometryKey));
        std::vector<const PreviewMeshGeometry::Triangle*> triangles;
        for (const auto& mesh : source)
            for (const auto& triangle : mesh)
                triangles.push_back(&triangle);

        // Prefix totals locate where each saved part starts in the combined face list
        std::vector<size_t> first{0};
        for (const auto& part : preview.parts)
            first.push_back(first.back() + part.count);
        if (!first.back() || first.back() != triangles.size())
            return {};

        // The bake can reverse a mirrored pair so locate each side in the baked geometry
        std::vector<float> centers(preview.parts.size());
        for (size_t i = 0; i < preview.parts.size(); ++i)
        {
            const auto& part = preview.parts[i];
            if (part.mirror < 0 || static_cast<size_t>(part.mirror) >= preview.parts.size() ||
                preview.parts[part.mirror].level == part.level)
                continue;
            float lower = INFINITY;
            float upper = -INFINITY;
            for (size_t j = first[i]; j < first[i + 1]; ++j)
                for (const auto& p : *triangles[j])
                {
                    float x;
                    std::memcpy(&x, &p[0], sizeof(x));
                    lower = std::min(lower, x);
                    upper = std::max(upper, x);
                }
            centers[i] = (lower + upper) * 0.5f;
        }

        // Index faces by position and count duplicates so each match consumes one source face
        struct FaceOpacity { int level; unsigned remaining; };
        std::map<PreviewMeshGeometry::Triangle, FaceOpacity> levels;
        for (size_t i = 0; i < preview.parts.size(); ++i)
        {
            const auto& part = preview.parts[i];
            int level = part.level;
            if (part.mirror >= 0 && static_cast<size_t>(part.mirror) < preview.parts.size() &&
                preview.parts[part.mirror].level != part.level)
            {
                const auto& mirror = preview.parts[part.mirror];
                const float actual = centers[i] - centers[part.mirror];
                const float expected = part.x - mirror.x;
                if (!std::isfinite(actual) || !std::isfinite(expected) || std::abs(actual) < 0.0001f ||
                    std::abs(expected) < 0.0001f || mirror.count != part.count)
                    return {};
                if ((actual < 0) != (expected < 0))
                    level = mirror.level;
            }

            for (size_t j = first[i]; j < first[i + 1]; ++j)
            {
                const auto [entry, inserted] = levels.try_emplace(*triangles[j], FaceOpacity{level, 0});
                if (!inserted && entry->second.level != level)
                    return {};
                ++entry->second.remaining;
            }
        }

        // Rebuild the opacity runs in material draw order to preserve the native paint
        std::vector<BuilderPreviewOpacity::Mesh> layout;
        size_t matched = 0;
        for (size_t i = 0; i < material.size(); ++i)
        {
            auto& mesh = layout.emplace_back(BuilderPreviewOpacity::Mesh{instance.mMeshes[i], {}, true});
            for (UINT face = 0; face < material[i].size(); ++face)
            {
                const auto entry = levels.find(material[i][face]);
                if (entry == levels.end() || !entry->second.remaining)
                    return {};
                --entry->second.remaining;
                const auto level = static_cast<uint8_t>(entry->second.level);
                if (!mesh.spans.empty() && mesh.spans.back().level == level)
                    ++mesh.spans.back().count;
                else
                    mesh.spans.push_back({face, 1, 0, level});
                ++matched;
            }
        }

        if (matched != triangles.size())
            return {};
        return layout;
    }

    void __fastcall RenderBatchedMesh(RenderWare::Mesh* mesh, void*)
    {
        if (builderPreviewDraw && mesh->pIndexBuffer)
        {
            const auto* model = static_cast<const Graphics::cMWModelInternal*>(builderPreviewDraw->model);
            for (const auto* instance : {model->mMeshLodHi.get(), model->mMeshLods[0].get()})
            {
                if (!instance || std::find(instance->mMeshes.begin(), instance->mMeshes.end(), mesh) ==
                    instance->mMeshes.end())
                    continue;
                auto [layout, inserted] = builderPreviewDraw->layouts.try_emplace(instance);
                if (inserted)
                {
                    // A painted part can be split over several draws in the full detail mesh
                    if (instance == model->mMeshLodHi.get())
                        layout->second = MatchBuilderMaterialGeometry(*instance, *builderPreviewDraw);

                    if (layout->second.empty())
                        layout->second = BuildBuilderMeshLayout(*instance, builderPreviewDraw->parts);
                }
                auto found = std::find_if(layout->second.begin(), layout->second.end(),
                    [mesh](const auto& item) { return item.mesh == mesh; });
                if (found != layout->second.end())
                {
                    const ScopedDrawValue activeMesh(builderPreviewMesh, &*found);
                    renderMesh(mesh);
                    return;
                }
            }
        }
        if (previewDraw && drawingPreviewSkin)
        {
            const auto* model = static_cast<const Graphics::cMWModelInternal*>(previewDraw->skin);
            const ScopedDrawValue boneOffset(previewBoneOffset);
            const ScopedDrawValue<const std::vector<size_t>*> skinRegions(previewSkinRegions, nullptr);
            for (const auto* instance : {model->mMeshLodHi.get(), model->mMeshLods[0].get(), model->mMeshLods[1].get(),
                model->mMeshLods[2].get(), model->mMeshLods[3].get()})
            {
                if (!instance)
                    continue;
                const auto found = std::find(instance->mMeshes.begin(), instance->mMeshes.end(), mesh);
                if (found == instance->mMeshes.end())
                    continue;
                // cBoneRange is (first palette joint, joint count)
                const auto range = 2 * static_cast<size_t>(found - instance->mMeshes.begin());
                const auto& ranges = instance->mBoneRanges;
                if (range + 1 < ranges.size() && ranges[range] >= 0 && ranges.back() > 0 &&
                    ranges[ranges.size() - 2] >= 0)
                {
                    previewBoneOffset = static_cast<size_t>(ranges[range]);
                    const auto paletteSize = static_cast<size_t>(ranges[ranges.size() - 2]) + ranges.back();
                    previewSkinRegions = &PreviewRegions(*previewDraw, paletteSize, *instance);
                }
                break;
            }
            renderMesh(mesh);
            return;
        }
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        auto* editor = !HasOpacityEdits() ? nullptr : Editors::GetEditor();
        if (!editor || !editor->IsActive() || editor->GetEditorModel() != editedModel)
        {
            renderMesh(mesh);
            return;
        }

        const int previousOpacity = currentOpacity;
        const auto* previousSkin = currentSkin;
        const auto matchesModel = [mesh](const auto* model) { return ModelContainsMesh(model, mesh); };
        const bool allowAttachmentLookup = !drawingIdentifiedModels && !drawingFadedModels;
        
        if (allowAttachmentLookup && !currentSkin && currentOpacity == fullOpacity)
            currentOpacity = FindAnimatedPartOpacity(*editor, matchesModel, false);
        
        if (caller == editorTargets.batchDrawReturn && !currentSkin && currentOpacity == fullOpacity)
            currentSkin = FindSkin(*editor, matchesModel);
        
        if (allowAttachmentLookup && caller == editorTargets.batchDrawReturn && !currentSkin && currentOpacity == fullOpacity &&
            (editor->IsMode(Editors::Mode::BuildMode) || IsBuilder(editedModel->mModelType)))
        {
            int matches = 0;
            for (const auto& part : editedModel->mRigblocks)
            {
                if (!part || (!ModelContainsMesh(part->mpModel.get(), mesh) &&
                    !ModelContainsMesh(part->field_14.get(), mesh)))
                    continue;
                ++matches;
                currentOpacity = IsRigblockLimb(part.get()) ? fullOpacity : GetPartOpacity(part.get());
            }

            // Shared geometry alone cannot identify which editable part is being drawn
            if (matches != 1)
                currentOpacity = fullOpacity;
        }
        renderMesh(mesh);
        currentOpacity = previousOpacity;
        currentSkin = previousSkin;
    }
}
