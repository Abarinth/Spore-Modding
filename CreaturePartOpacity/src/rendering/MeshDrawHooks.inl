#pragma once

#include "SkinRendering.inl"

namespace
{
    // Check the baked part ranges before assigning opacity to the two sides of a mirrored pair
    bool ResolveBuilderSpans(IDirect3DDevice9* device, const SkinGeometry::DrawRange& range,
        BuilderPreviewOpacity::Mesh& mesh, const std::vector<BuilderPreviewOpacity::Part>& parts)
    {
        // If we can't map this mesh to parts, keep drawing it normally on later frames
        if (mesh.resolved)
            return *mesh.resolved;
        mesh.resolved = false;

        const auto differentMirror = [&](const BuilderPreviewOpacity::Span& span)
        {
            const auto& part = parts[span.part];
            return part.mirror >= 0 && static_cast<size_t>(part.mirror) < parts.size() &&
                parts[part.mirror].level != part.level;
        };
        if (std::any_of(mesh.spans.begin(), mesh.spans.end(), differentMirror))
        {
            SkinGeometry::Mesh geometry;
            geometry.range = range;
            Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9> declaration;
            if (FAILED(device->GetVertexDeclaration(&declaration)) || !declaration ||
                FAILED(device->GetStreamSource(0, &geometry.vertexBuffer, &geometry.offset, &geometry.stride)) ||
                !geometry.vertexBuffer || FAILED(device->GetIndices(&geometry.indexBuffer)) ||
                !geometry.indexBuffer || !SkinGeometry::ReadIndices(geometry))
                return false;

            // Find the position field in the current vertex stream
            std::array<D3DVERTEXELEMENT9, MAXD3DDECLLENGTH + 1> elements{};
            UINT elementCount = static_cast<UINT>(elements.size());
            if (FAILED(declaration->GetDeclaration(elements.data(), &elementCount)))
                return false;
            const auto end = elements.begin() + elementCount;
            const auto position = std::find_if(elements.begin(), end, [](const auto& element)
            {
                return element.Stream == 0 && element.Usage == D3DDECLUSAGE_POSITION &&
                    element.UsageIndex == 0 && element.Type == D3DDECLTYPE_FLOAT3;
            });
            const auto firstVertex = static_cast<int64_t>(range.baseVertex) + range.minVertex;
            if (position == end || position->Offset + sizeof(float) > geometry.stride ||
                firstVertex < 0 || !range.vertexCount || range.vertexCount > 65536)
                return false;
            void* mapped = nullptr;
            if (FAILED(geometry.vertexBuffer->Lock(geometry.offset + static_cast<UINT>(firstVertex) * geometry.stride,
                range.vertexCount * geometry.stride, &mapped, D3DLOCK_READONLY)))
                return false;

            // Measure each mirrored span along X using its indexed vertices
            const auto* data = static_cast<const unsigned char*>(mapped) + position->Offset;
            std::vector<float> centers(mesh.spans.size());
            for (size_t i = 0; i < mesh.spans.size(); ++i)
            {
                const auto& span = mesh.spans[i];
                if (!differentMirror(span))
                    continue;
                float min = INFINITY;
                float max = -INFINITY;
                for (UINT j = span.first * 3; j < (span.first + span.count) * 3; ++j)
                {
                    float x;
                    std::memcpy(&x, data + (geometry.indices[j] - range.minVertex) * geometry.stride, sizeof(x));
                    min = std::min(min, x);
                    max = std::max(max, x);
                }
                centers[i] = (min + max) * 0.5f;
            }
            geometry.vertexBuffer->Unlock();

            // Swap the assigned levels if the bake reversed the saved left and right order
            for (size_t i = 0; i < mesh.spans.size(); ++i)
            {
                const auto& span = mesh.spans[i];
                if (!differentMirror(span))
                    continue;
                const auto& part = parts[span.part];
                const auto mirror = std::find_if(mesh.spans.begin(), mesh.spans.end(), [&](const auto& other)
                {
                    return other.part == static_cast<size_t>(part.mirror);
                });
                if (mirror == mesh.spans.end())
                    return false;
                const size_t other = static_cast<size_t>(mirror - mesh.spans.begin());
                const float actual = centers[i] - centers[other];
                const float expected = part.x - parts[part.mirror].x;
                if (!std::isfinite(actual) || !std::isfinite(expected) ||
                    std::abs(actual) < 0.0001f || std::abs(expected) < 0.0001f)
                    return false;
                if ((actual < 0) != (expected < 0))
                {
                    if (span.count != mirror->count)
                        return false;
                    mesh.spans[i].level = parts[part.mirror].level;
                }
            }
        }

        // Merge adjacent ranges at the same level to reduce draw calls
        size_t count = 0;
        for (const auto span : mesh.spans)
        {
            if (count && mesh.spans[count - 1].level == span.level)
                mesh.spans[count - 1].count += span.count;
            else
                mesh.spans[count++] = span;
        }
        mesh.spans.resize(count);
        mesh.resolved = true;
        return true;
    }

    HRESULT STDMETHODCALLTYPE DrawWithOpacity(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
        INT vertex, UINT minVertex, UINT vertices, UINT firstIndex, UINT primitives)
    {
        const auto draw = [=] { return drawIndexed(device, type, vertex, minVertex, vertices, firstIndex, primitives); };
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        const SkinGeometry::DrawRange range{vertex, minVertex, vertices, firstIndex, primitives};

        // Draw the solid builder ranges first so the faded ones can blend over them
        if (builderPreviewDraw && builderPreviewMesh && caller == editorTargets.indexedDrawReturn && type == D3DPT_TRIANGLELIST &&
            firstIndex == builderPreviewMesh->mesh->firstIndex + builderPreviewMesh->mesh->pIndexBuffer->startIndex &&
            primitives == builderPreviewMesh->mesh->triangleCount &&
            ResolveBuilderSpans(device, range, *builderPreviewMesh, builderPreviewDraw->parts))
        {
            // Each span starts at a triangle so convert its offset to an index offset
            const auto drawPart = [&](const BuilderPreviewOpacity::Span& part)
            {
                return drawIndexed(device, type, vertex, minVertex, vertices, firstIndex + 3 * part.first, part.count);
            };
            HRESULT result = D3D_OK;
            const auto& parts = builderPreviewMesh->spans;
            const bool seaPreview = seaPreviewDraw && seaPreviewDraw->capturing &&
                seaPreviewDraw->creation.has_value();
            const bool replayingSea = seaPreviewDraw && seaPreviewDraw->replaying;
            for (const auto& part : parts)
                if (!replayingSea && part.level == fullOpacity && SUCCEEDED(result))
                    result = drawPart(part);
            if (drawingOpacityShadow || FAILED(result))
                return result;

            // The scene draw will return for faded hull ranges once the water is in the frame
            if (seaPreview && !replayingSea)
            {
                seaPreviewDraw->hasFadedParts |= std::any_of(parts.begin(), parts.end(),
                    [](const auto& part) { return part.level > 0 && part.level < fullOpacity; });
                return result;
            }
            bool hasDepth = true;
            for (const auto& part : parts)
                if (part.level > 0 && part.level < fullOpacity)
                    hasDepth &= SUCCEEDED(DrawSurfaceDepth(device, [&] { return drawPart(part); }));
            for (const auto& part : parts)
                if (part.level > 0 && part.level < fullOpacity && SUCCEEDED(result))
                    result = DrawWithBlend(device, part.level, [&] { return drawPart(part); }, false,
                        hasDepth ? SurfacePass::Color : SurfacePass::None);
            return result;
        }
        // Each preview mesh can have a different bone palette
        if (previewDraw && drawingPreviewSkin && previewSkinRegions && caller == editorTargets.indexedDrawReturn &&
            type == D3DPT_TRIANGLELIST)
        {
            auto& preview = *previewDraw;
            const auto result = DrawSkinWithOpacity(device, range, preview.animation, *previewSkinRegions,
                preview.levels, preview.limbGroups, preview.meshes, previewBoneOffset, &preview);
            if (result)
                return *result;
        }
        if (caller != editorTargets.indexedDrawReturn && !currentSkin && currentOpacity == fullOpacity)
            return draw();

        if (currentSkin)
        {
            if (type == D3DPT_TRIANGLELIST && HasSkinOpacity())
            {
                auto* editor = Editors::GetEditor();
                auto* actor = editor ? GetEditorActor(*editor) : nullptr;
                if (actor && actor->p_cid)
                {
                    const bool usePaintMapping = editor->IsMode(Editors::Mode::PaintMode) ||
                        (editor->IsMode(Editors::Mode::PlayMode) && paintSkinRegions.creature == actor->p_cid &&
                            paintSkinRegions.model == actor->GetModel());
                    const auto currentClassification = usePaintMapping ? SkinRegions{} : ClassifySkin(actor);
                    const auto& classification = usePaintMapping ? GetPaintSkinRegions(*actor) : currentClassification;
                    if (const auto result = DrawSkinWithOpacity(device, range, actor->p_cid,
                        classification.regions, classification.Levels(), classification.limbGroups, skinMeshes))
                        return *result;
                }
            }

            // Try the atlas mask if the skin draw couldn't handle this mesh
            std::array<MaskRegion, OpacityShader::maxRegions> regions{};
            const auto count = FindMaskRegions(*currentSkin, regions);
            PixelShader shader;
            VertexShader vertexShader;
            if (count && SUCCEEDED(device->GetPixelShader(&shader)) && shader)
            {
                device->GetVertexShader(&vertexShader);
                const auto& masks = GetMaskShaders(device, shader, vertexShader, count);
                std::array<Math::Rectangle, OpacityShader::maxRegions> bounds{};
                std::array<float, 4 * OpacityShader::maxRegions> savedOutside{};
                std::array<float, 4> savedInside{};
                if (masks.outside && masks.inside &&
                    SUCCEEDED(device->GetPixelShaderConstantF(masks.outsideStart, savedOutside.data(), count)) &&
                    SUCCEEDED(device->GetPixelShaderConstantF(masks.insideStart, savedInside.data(), 1)))
                {
                    // Keep the native paint shader and change only which atlas rectangles it draws
                    for (size_t i = 0; i < count; ++i)
                        bounds[i] = regions[i].bounds;
                    const bool ready = (!masks.relay || SUCCEEDED(device->SetVertexShader(masks.relay.Get()))) &&
                        SUCCEEDED(device->SetPixelShader(masks.outside.Get())) &&
                        SUCCEEDED(device->SetPixelShaderConstantF(masks.outsideStart, &bounds[0].x1, count));
                    if (ready)
                    {
                        auto result = draw();
                        if (SUCCEEDED(result) && SUCCEEDED(device->SetPixelShader(masks.inside.Get())))
                        {
                            // THIS IS GETTING PAINFULLY INDENTED
                            // TODO : Rewrite this cleaner, it works but... An eyesore

                            for (size_t i = 0; SUCCEEDED(result) && i < count; ++i)
                            {
                                const auto& region = regions[i];
                                if (region.level == 0)
                                    continue;
                                result = device->SetPixelShaderConstantF(masks.insideStart, &region.bounds.x1, 1);
                                if (SUCCEEDED(result))
                                {
                                    const bool hasDepth = SUCCEEDED(DrawSurfaceDepth(device, draw));
                                    result = DrawWithBlend(device, region.level, draw, false,
                                        hasDepth ? SurfacePass::Color : SurfacePass::None);
                                }
                            }
                        }
                        device->SetPixelShader(shader.Get());
                        if (masks.relay)
                            device->SetVertexShader(vertexShader.Get());
                        device->SetPixelShaderConstantF(masks.outsideStart, savedOutside.data(), count);
                        device->SetPixelShaderConstantF(masks.insideStart, savedInside.data(), 1);
                        return result;
                    }
                    // Setup may have changed the shader or its constants before failing
                    device->SetPixelShader(shader.Get());
                    if (masks.relay)
                        device->SetVertexShader(vertexShader.Get());
                    device->SetPixelShaderConstantF(masks.outsideStart, savedOutside.data(), count);
                }
            }
        }
        return DrawWithBlend(device, currentOpacity, draw, !drawingFadedModels);
    }

    // Identify the model before its mesh draws so the device hooks inherit the right opacity
    void __fastcall DrawEditorPart(Graphics::cModelInstance* instance, void*, RenderWare::Mesh* mesh,
        int index, void* materialParameters, void* drawParameters)
    {
        const int previousOpacity = currentOpacity;
        const auto* previousSkin = currentSkin;
        auto* editor = !HasOpacityEdits() ? nullptr : Editors::GetEditor();
        if (editor && editor->IsActive() && editor->GetEditorModel() == editedModel)
        {
            const auto matches = [instance](const auto* model) { return DrawsModel(instance, model); };
            if (!drawingIdentifiedModels && !drawingFadedModels && currentOpacity == fullOpacity)
            {
                if (editor->IsMode(Editors::Mode::BuildMode) || IsBuilder(editedModel->mModelType))
                    currentOpacity = FindBuildPartOpacity(matches);
                if (currentOpacity == fullOpacity)
                    currentOpacity = FindAnimatedPartOpacity(*editor, matches);
            }
            if (currentOpacity == fullOpacity)
                currentSkin = FindSkin(*editor, matches);
        }
        drawPart(instance, mesh, index, materialParameters, drawParameters);
        currentOpacity = previousOpacity;
        currentSkin = previousSkin;
    }

    int __fastcall DrawDynamicModel(Graphics::cModelInstance* instance, void*, void* drawArguments,
        void* materialInfo)
    {
        const int previousOpacity = currentOpacity;
        const auto* previousSkin = currentSkin;
        const auto previousTriangle = nextSkinTriangle;
        auto* editor = instance->field_EC && HasOpacityEdits() ? Editors::GetEditor() : nullptr;
        if (editor && editor->IsActive() && editor->GetEditorModel() == editedModel)
        {
            const auto matches = [instance](const auto* model) { return DrawsModel(instance, model); };
            if (!drawingIdentifiedModels && !drawingFadedModels && currentOpacity == fullOpacity)
            {
                if (editor->IsMode(Editors::Mode::BuildMode) || IsBuilder(editedModel->mModelType))
                    currentOpacity = FindBuildPartOpacity(matches);
                if (currentOpacity == fullOpacity)
                    currentOpacity = FindAnimatedPartOpacity(*editor, matches);
            }
            if (currentOpacity == fullOpacity)
                currentSkin = FindSkin(*editor, matches);
        }

        // DrawNonindexedWithOpacity uses currentSkin and nextSkinTriangle to map streamed triangles to body regions
        // Start at the first triangle of this model and let the draw hook advance the cursor across batches
        nextSkinTriangle = 0;
        const auto result = currentOpacity ? drawModel(instance, drawArguments, materialInfo) : 0;
        currentOpacity = previousOpacity;
        currentSkin = previousSkin;
        nextSkinTriangle = previousTriangle;
        return result;
    }
}
