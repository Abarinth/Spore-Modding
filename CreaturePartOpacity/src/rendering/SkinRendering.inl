#pragma once

#include "ModelWorldRendering.inl"

namespace
{
    template <class Matches>
    const Editors::cEditorSkinMesh* FindSkin(Editors::cEditor& editor, Matches matches)
    {
        auto* editorSkin = editor.GetSkin();
        if (!editorSkin)
            return nullptr;

        // The editor and thumbnail renderer can both own skin meshes
        for (auto* collection : {editorSkin, editor.field_154.get()})
            if (collection)
                for (const auto* skin : {collection->mpMesh, collection->mpMeshHQ})
                    if (skin && matches(skin->mpModel.get()))
                        return skin;

        auto* actor = GetEditorActor(editor);
        if (actor && matches(actor->GetModel()))
            return editorSkin->mpMeshHQ ? editorSkin->mpMeshHQ : editorSkin->mpMesh;
        return nullptr;
    }

    size_t FindMaskRegions(const Editors::cEditorSkinMesh& skin,
        std::array<MaskRegion, OpacityShader::maxRegions>& regions)
    {
        size_t count = 0;
        if (!skin.mpCreatureData)
            return count;
        auto* editor = Editors::GetEditor();
        auto* actor = editor ? GetEditorActor(*editor) : nullptr;
        for (const auto& part : skin.mRigblocks)
        {
            const int level = GetPartOpacity(part.get());
            // Skip atlas entries for separate attachments or we'll cut holes in the body
            if (level == fullOpacity || IsLimb(part.get()) || FindAnimatedAttachment(actor, *part))
                continue;
            const int index = part->field_DD0.mIndex;
            if (index < 0 || static_cast<size_t>(index) >= skin.mUVs.size() ||
                static_cast<size_t>(index) >= skin.mpCreatureData->mRigblocks.size() ||
                skin.mpCreatureData->mRigblocks[index].mInstanceID != part->mInstanceID)
                continue;
            const auto& block = skin.mpCreatureData->mRigblocks[index];
            if (!(block.mFlags & Editors::cCreatureDataResource::kFlagIsBaked))
                continue;
            const auto& bounds = skin.mUVs[index];
            if (bounds.x2 > bounds.x1 && bounds.y2 > bounds.y1)
            {
                if (count == regions.size())
                    return 0;
                regions[count++] = {bounds, level};
            }
        }
        return count;
    }

    template<class Shader>
    bool ReadShader(Shader& shader, std::vector<DWORD>& code)
    {
        UINT bytes = 0;
        if (!shader || FAILED(shader->GetFunction(nullptr, &bytes)) || bytes % sizeof(DWORD) || !bytes)
            return false;
        code.resize(bytes / sizeof(DWORD));
        return SUCCEEDED(shader->GetFunction(code.data(), &bytes));
    }

    const MaskShaders& GetMaskShaders(IDirect3DDevice9* device, PixelShader& shader, VertexShader& vertex, size_t count)
    {
        const auto cached = std::find_if(maskShaders.begin(), maskShaders.end(), [&](const auto& entry)
        {
            return entry.original.Get() == shader.Get() && entry.originalVertex.Get() == vertex.Get() &&
                entry.regionCount == count;
        });
        if (cached != maskShaders.end())
            return *cached;

        if (maskShaders.size() >= 48)
            maskShaders.clear();
        auto& masks = maskShaders.emplace_back();
        masks.original = shader;
        masks.originalVertex = vertex;
        masks.regionCount = count;
        std::vector<DWORD> source;
        if (!ReadShader(shader, source))
            return masks;

        std::vector<DWORD> program;

        // Draw everywhere outside the faded rectangles once and then blend each rectangle separately
        const auto makePixelPair = [&](DWORD semantic)
        {
            return OpacityShader::MakeMaskShader(source, count, false, masks.outsideStart, program, semantic) &&
                SUCCEEDED(device->CreatePixelShader(program.data(), masks.outside.ReleaseAndGetAddressOf())) &&
                OpacityShader::MakeMaskShader(source, 1, true, masks.insideStart, program, semantic) &&
                SUCCEEDED(device->CreatePixelShader(program.data(), masks.inside.ReleaseAndGetAddressOf()));
        };

        // Pass the UVs through the vertex shader if the pixel shader doesn't get them
        if (!makePixelPair(0))
        {
            std::vector<DWORD> vertexSource;
            if (ReadShader(vertex, vertexSource))
            {
                constexpr DWORD relaySemantic = 15;
                if (OpacityShader::RelayVertexUv(vertexSource, relaySemantic, program) &&
                    SUCCEEDED(device->CreateVertexShader(program.data(), &masks.relay)) &&
                    !makePixelPair(relaySemantic))
                    masks.relay.Reset();
            }
        }

        if ((!masks.outside || !masks.inside) && !reportedShaderFailure)
        {
            reportedShaderFailure = true;
            ModAPI::Log("CreaturePartOpacity: the baked mask could not be applied to pixel shader %08x",
                source.front());
        }
        return masks;
    }

    // Restore only the states we managed to set
    class TemporaryRenderStates
    {
    public:
        explicit TemporaryRenderStates(IDirect3DDevice9* device) : device(device) {}

        ~TemporaryRenderStates() { Restore(); }

        void Restore()
        {
            while (applied > 0)
            {
                --applied;
                device->SetRenderState(saved[applied].first, saved[applied].second);
            }
        }

        bool Set(D3DRENDERSTATETYPE state, DWORD value)
        {
            DWORD previous = 0;
            if (FAILED(device->GetRenderState(state, &previous)) ||
                FAILED(device->SetRenderState(state, value)))
                return false;
            saved[applied++] = {state, previous};
            return true;
        }

        bool Apply(DWORD factor, bool preserveDepthWrites)
        {
            static constexpr std::array<D3DRENDERSTATETYPE, 7> states = {
                D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP,
                D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_BLENDFACTOR, D3DRS_ZWRITEENABLE
            };
            const std::array<DWORD, 7> values = {
                TRUE, D3DBLEND_BLENDFACTOR, D3DBLEND_INVBLENDFACTOR,
                D3DBLENDOP_ADD, FALSE, factor, FALSE
            };
            // Keep the attachment's depth writes or later opaque geometry can cover it
            const size_t count = preserveDepthWrites ? states.size() - 1 : states.size();
            for (size_t i = 0; i < count; ++i)
                if (!Set(states[i], values[i]))
                    return false;
            return true;
        }

    private:
        IDirect3DDevice9* device;
        std::array<std::pair<D3DRENDERSTATETYPE, DWORD>, 8> saved{};
        size_t applied = 0;
    };

    template <class Draw>
    HRESULT DrawSurfaceDepth(IDirect3DDevice9* device, Draw draw)
    {
        constexpr std::array<D3DRENDERSTATETYPE, 4> colorWrites = {
            D3DRS_COLORWRITEENABLE, D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3
        };
        TemporaryRenderStates states(device);
        for (size_t target = 0; target < colorTargetCount; ++target)
            if (!states.Set(colorWrites[target], 0))
                return D3DERR_INVALIDCALL;
        if (!states.Set(D3DRS_ZWRITEENABLE, TRUE))
            return D3DERR_INVALIDCALL;
        return draw();
    }

    bool SuppressOpacityDraw(int level)
    {
        // Blending corrupts the depth packed into the shadow target
        return level == 0 || (drawingOpacityShadow && level != fullOpacity);
    }

    template <class Draw>
    HRESULT DrawWithBlend(IDirect3DDevice9* device, int level, Draw draw, bool preserveDepthWrites = true,
        SurfacePass pass = surfacePass)
    {
        if (SuppressOpacityDraw(level))
            return D3D_OK;

        if (pass == SurfacePass::Depth)
        {
            if (level != fullOpacity && FAILED(DrawSurfaceDepth(device, draw)))
                surfaceDepthFailed = true;
            return D3D_OK;
        }

        if (level == fullOpacity)
            return draw();

        // Round whole percent opacity to the byte value used by the blend factor
        const DWORD alpha = (255 * level + fullOpacity / 2) / fullOpacity;
        TemporaryRenderStates states(device);

        // After a depth pass only blend the pixels that match the depth already written
        if (!states.Apply(D3DCOLOR_ARGB(alpha, alpha, alpha, alpha), preserveDepthWrites) ||
            (pass == SurfacePass::Color && !states.Set(D3DRS_ZFUNC, D3DCMP_EQUAL)))
        {
            states.Restore();
        }
        return draw();
    }

    struct SkinRegions
    {
        // Joints map to part regions while region zero is the torso and limb segments share a group
        std::vector<size_t> regions;
        std::vector<Editors::EditorRigblock*> parts;
        std::vector<size_t> limbGroups;

        std::vector<uint8_t> Levels() const
        {
            std::vector<uint8_t> levels;
            if (!parts.empty())
            {
                levels.push_back(static_cast<uint8_t>(torsoOpacity));
                for (size_t region = 1; region < parts.size(); ++region)
                    levels.push_back(static_cast<uint8_t>(GetPartOpacity(parts[region])));
            }
            return levels;
        }
    };

    SkinRegions ClassifySkin(const Anim::AnimatedCreature* actor)
    {
        if (!actor || !actor->p_cid)
            return {};
        SkinRegions result;
        const auto& blocks = actor->p_cid->blocks;
        result.regions.resize(blocks.size());
        result.parts.push_back(nullptr);
        result.limbGroups.push_back(0);
        std::unordered_map<const Editors::EditorRigblock*, size_t> groupsByRoot;

        // Use the serialized block ID because the animation vector has a different order
        for (size_t bone = 0; bone < blocks.size(); ++bone)
        {
            const auto* block = blocks[bone].pBlock;
            if (!block || block->blockID < 0 || static_cast<size_t>(block->blockID) >= result.regions.size() ||
                !(block->capabilities.capFlags & Anim::CreatureBlock::kCapFlagLimb))
                continue;
            const auto found = std::find_if(editedModel->mRigblocks.begin(), editedModel->mRigblocks.end(),
                [block](const auto& part)
                {
                    return IsProceduralLimb(part.get()) && part->field_DD0.mIndex == block->blockID &&
                        part->mInstanceID == block->instanceID && part->mGroupID == block->groupID;
                });
            if (found == editedModel->mRigblocks.end() || result.regions[block->blockID])
                continue;
            auto* part = found->get();
            const auto region = result.parts.size();
            result.regions[block->blockID] = region;
            result.parts.push_back(part);
            result.limbGroups.push_back(groupsByRoot.try_emplace(LimbRoot(part), region).first->second);
        }

        return result;
    }

    struct PaintSkinRegions
    {
        const Anim::anim_cid* creature = nullptr;
        const Graphics::Model* model = nullptr;
        SkinRegions classification;
        std::unordered_map<const Editors::EditorRigblock*, int> partIndices;
        const Graphics::cModelInstance* pickInstance = nullptr;
        std::vector<SkinGeometry::Mesh> pickMeshes;
    };
    PaintSkinRegions paintSkinRegions;

    const SkinRegions& GetPaintSkinRegions(Anim::AnimatedCreature& actor)
    {
        auto* model = actor.GetModel();
        if (paintSkinRegions.creature != actor.p_cid || paintSkinRegions.model != model)
        {
            // Repainting can change the rigblock lookup without rebaking the actor's bone indices
            paintSkinRegions = {actor.p_cid, model, ClassifySkin(&actor), {}};
            for (const auto& part : editedModel->mRigblocks)
                paintSkinRegions.partIndices.emplace(part.get(), part->field_DD0.mIndex);
        }
        return paintSkinRegions.classification;
    }

    int GetAnimatedPartIndex(Anim::AnimatedCreature& actor, const Editors::EditorRigblock& part)
    {
        if (paintSkinRegions.creature == actor.p_cid && paintSkinRegions.model == actor.GetModel())
        {
            const auto found = paintSkinRegions.partIndices.find(&part);
            if (found != paintSkinRegions.partIndices.end())
                return found->second;
        }
        return part.field_DD0.mIndex;
    }

    struct SkinSurface
    {
        // Native Skinner mesh consumed by cEditorSkinMesh's streaming draw
        uint32_t header[2];
        eastl::vector<Math::Vector3> positions;
        eastl::vector<Math::Vector3> normals;
        eastl::vector<Math::Vector2> uv;
        eastl::vector<Math::Vector4> tangents;
        eastl::vector<uint32_t> positionIndices;
    };
    static_assert(offsetof(SkinSurface, positionIndices) == 0x58);

    struct EditSkinCache
    {
        const SkinSurface* surface = nullptr;
        const Math::Vector3* positions = nullptr;
        const uint32_t* indices = nullptr;
        size_t indexCount = 0;
        std::vector<size_t> triangleRegions;
    };
    EditSkinCache editSkin;

    // Keep the bind pose and rigblock map because selecting an attachment can drop the idle actor
    struct BindSkin
    {
        const Graphics::Model* model = nullptr;
        const Anim::anim_cid* creature = nullptr;
        SkinRegions classification;
        std::vector<SkinGeometry::VertexBones> vertices;
    };
    BindSkin bindSkin;

    bool ReadSkinVertices(const RenderWare::Mesh& mesh, SkinGeometry::Mesh& readback)
    {
        const auto* source = mesh.vertexBuffersCount ? mesh.pVertexBuffers[0] : nullptr;
        if (!source || !source->pVertexDescription || !source->pDXBuffer)
            return false;
        const auto* description = source->pVertexDescription;
        UINT position = UINT_MAX, joints = UINT_MAX, weights = UINT_MAX;
        for (UINT i = 0; i < description->elementsCount; ++i)
        {
            const auto& element = description->elements[i];
            if (element.stream || element.usageIndex)
                continue;
            if (element.usage == D3DDECLUSAGE_POSITION && element.type == D3DDECLTYPE_FLOAT3)
                position = element.offset;
            if (element.usage == D3DDECLUSAGE_BLENDINDICES && element.type == D3DDECLTYPE_UBYTE4)
                joints = element.offset;
            if (element.usage == D3DDECLUSAGE_BLENDWEIGHT && element.type == D3DDECLTYPE_UBYTE4N)
                weights = element.offset;
        }
        if (position == UINT_MAX || joints == UINT_MAX || weights == UINT_MAX)
            return false;

        readback.vertexBuffer = source->pDXBuffer;
        readback.range.minVertex = static_cast<UINT>(mesh.firstVertex);
        readback.range.vertexCount = static_cast<UINT>(mesh.vertexCount);
        readback.stride = source->stride;

        // Renderware gives the base in vertices while direct3d uses a byte offset
        readback.offset = source->baseVertexIndex * source->stride;
        return SkinGeometry::ReadVertices(readback, position, joints, weights);
    }

    std::vector<SkinGeometry::VertexBones> ReadActorSkin(Anim::AnimatedCreature& actor)
    {
        const auto* model = static_cast<const Graphics::cMWModelInternal*>(actor.GetModel());
        if (!model)
            return {};
        const auto& instance = model->mMeshLods[0];
        if (!instance)
            return {};
        for (const auto* mesh : instance->mMeshes)
        {
            SkinGeometry::Mesh readback;
            if (mesh && ReadSkinVertices(*mesh, readback))
                return std::move(readback.bones);
        }
        return {};
    }

    void UpdateBindSkin(Editors::cEditor& editor)
    {
        auto* actor = GetEditorActor(editor);
        auto* model = actor ? actor->GetModel() : nullptr;
        if (!model)
        {
            bindSkin.model = nullptr;
            bindSkin.creature = nullptr;
            return;
        }
        if (model == bindSkin.model && actor->p_cid == bindSkin.creature)
            return;

        auto classification = ClassifySkin(actor);
        auto vertices = ReadActorSkin(*actor);
        if (classification.parts.empty() || vertices.empty())
            return;

        // Sort by X so the streamed skin can look up nearby bind pose vertices
        std::sort(vertices.begin(), vertices.end(), [](const auto& a, const auto& b)
        {
            return a.position.x < b.position.x;
        });
        bindSkin = {model, actor->p_cid, std::move(classification), std::move(vertices)};
        editSkin = {};
    }

    bool UpdateEditSkin(const SkinSurface& surface)
    {
        if (editSkin.surface == &surface && editSkin.positions == surface.positions.data() &&
            editSkin.indices == surface.positionIndices.data() && editSkin.indexCount == surface.positionIndices.size())
            return true;

        const auto& vertices = bindSkin.vertices;
        if (vertices.empty() || surface.positions.empty() || surface.positions.size() > 65536 ||
            surface.positionIndices.size() > 300000)
            return false;

        // Spore can shift the idle mesh to the floor while the editable mesh stays in editor coordinates
        // Only shift an axis when both ends agree that the meshes differ by a translation on that axis
        const auto axisOffset = [&](float Math::Vector3::*axis)
        {
            const auto editable = std::minmax_element(surface.positions.begin(), surface.positions.end(),
                [axis](const auto& a, const auto& b) { return a.*axis < b.*axis; });
            const auto animated = std::minmax_element(vertices.begin(), vertices.end(),
                [axis](const auto& a, const auto& b) { return a.position.*axis < b.position.*axis; });
            const float lower = animated.first->position.*axis - (*editable.first).*axis;
            const float upper = animated.second->position.*axis - (*editable.second).*axis;
            // Allow small rounding differences between the two bakes
            constexpr float tolerance = 0.001f;
            return std::abs(lower - upper) <= tolerance && std::abs(lower) > tolerance
                ? (lower + upper) * 0.5f : 0.0f;
        };
        const Math::Vector3 offset{axisOffset(&Math::Vector3::x), axisOffset(&Math::Vector3::y),
            axisOffset(&Math::Vector3::z)};

        // The streamed surface has positions but needs the bind pose bone weights
        std::vector<const SkinGeometry::VertexBones*> matches;
        matches.reserve(surface.positions.size());
        for (const auto& editablePosition : surface.positions)
        {
            const auto position = editablePosition + offset;
            const auto middle = std::lower_bound(vertices.begin(), vertices.end(), position.x,
                [](const auto& v, float x) { return v.position.x < x; });
            const auto* best = &vertices.front();
            float bestDistance = (best->position - position).SquaredLength();

            // Stop searching once the X distance alone rules out a closer match
            const auto search = [&](auto first, auto last)
            {
                for (auto it = first; it != last; ++it)
                {
                    const auto delta = it->position - position;
                    if (delta.x * delta.x >= bestDistance)
                        break;
                    const float distance = delta.SquaredLength();
                    if (distance < bestDistance)
                    {
                        bestDistance = distance;
                        best = &*it;
                    }
                }
            };
            search(middle, vertices.end());
            search(std::make_reverse_iterator(middle), vertices.rend());
            matches.push_back(best);
        }

        // Combine the weights from all three corners to choose the region for each triangle
        std::vector<size_t> triangleRegions;
        triangleRegions.reserve(surface.positionIndices.size() / 3);
        SkinGeometry::TriangleInfluence influence(bindSkin.classification.limbGroups);
        for (size_t i = 0; i + 2 < surface.positionIndices.size(); i += 3)
        {
            for (size_t corner = 0; corner < 3; ++corner)
            {
                const auto index = surface.positionIndices[i + corner];
                if (index >= matches.size())
                    return false;
                influence.AddVertex(*matches[index], bindSkin.classification.regions);
            }
            triangleRegions.push_back(influence.TakeDominantRegion());
        }
        editSkin = {&surface, surface.positions.data(), surface.positionIndices.data(),
            surface.positionIndices.size(), std::move(triangleRegions)};
        return true;
    }

    HRESULT DrawEditSkinWithOpacity(IDirect3DDevice9* device, UINT start, UINT count,
        size_t firstTriangle)
    {
        const auto levels = bindSkin.classification.Levels();
        const auto* surface = reinterpret_cast<const SkinSurface*>(currentSkin->field_34);
        const bool mapped = !levels.empty() && surface && UpdateEditSkin(*surface) &&
            firstTriangle + count <= editSkin.triangleRegions.size();

        // Group consecutive triangles at the same opacity into one draw
        struct Span { UINT first; UINT count; int level; };
        std::vector<Span> spans;
        for (UINT i = 0; i < count; ++i)
        {
            const int level = mapped ? levels[editSkin.triangleRegions[firstTriangle + i]] : torsoOpacity;
            if (spans.empty() || spans.back().level != level)
                spans.push_back({i, 1, level});
            else
                ++spans.back().count;
        }

        const auto draw = [&](const Span& span)
        {
            return drawPrimitive(device, D3DPT_TRIANGLELIST, start + span.first * 3, span.count);
        };
        HRESULT result = D3D_OK;
        for (const auto& span : spans)
            if (span.level == fullOpacity && SUCCEEDED(result))
                result = draw(span);
        if (drawingOpacityShadow)
            return result;

        // Write depth for the faded spans first so only the nearest surface contributes color
        bool hasDepth = true;
        for (const auto& span : spans)
            if (span.level > 0 && span.level < fullOpacity && SUCCEEDED(result))
                hasDepth &= SUCCEEDED(DrawSurfaceDepth(device, [&] { return draw(span); }));
        for (const auto& span : spans)
            if (span.level > 0 && span.level < fullOpacity && SUCCEEDED(result))
                result = DrawWithBlend(device, span.level, [&] { return draw(span); }, false,
                    hasDepth ? SurfacePass::Color : SurfacePass::None);
        return result;
    }

    HRESULT STDMETHODCALLTYPE DrawNonindexedWithOpacity(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
        UINT start, UINT count)
    {
        const auto draw = [=] { return drawPrimitive(device, type, start, count); };
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        if (currentSkin && type == D3DPT_TRIANGLELIST && caller == editorTargets.streamedDrawReturn)
        {
            const auto firstTriangle = nextSkinTriangle;
            nextSkinTriangle += count;
            if ((worldDrawScope || drawingOpacityShadow) && HasSkinOpacity())
                return DrawEditSkinWithOpacity(device, start, count, firstTriangle);
        }
        return DrawWithBlend(device, currentOpacity, draw, !drawingFadedModels);
    }

    HRESULT STDMETHODCALLTYPE DrawImmediateWithOpacity(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
        UINT count, const void* vertices, UINT stride)
    {
        // DrawPrimitiveUP clears stream zero so do the same when opacity skips the draw
        if (SuppressOpacityDraw(currentOpacity))
            return device->SetStreamSource(0, nullptr, 0, 0);

        return DrawWithBlend(device, currentOpacity, [&]
        {
            return drawPrimitiveUp(device, type, count, vertices, stride);
        }, !drawingFadedModels);
    }

    HRESULT STDMETHODCALLTYPE DrawImmediateIndexedWithOpacity(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
        UINT minVertex, UINT vertices, UINT primitives, const void* indices, D3DFORMAT format,
        const void* vertexData, UINT stride)
    {
        // DrawIndexedPrimitiveUP also clears the index buffer
        if (SuppressOpacityDraw(currentOpacity))
        {
            const auto streamResult = device->SetStreamSource(0, nullptr, 0, 0);
            const auto indexResult = device->SetIndices(nullptr);
            return FAILED(streamResult) ? streamResult : indexResult;
        }

        return DrawWithBlend(device, currentOpacity, [&]
        {
            return drawIndexedUp(device, type, minVertex, vertices, primitives, indices, format, vertexData, stride);
        }, !drawingFadedModels);
    }

    // Put the baked vertices back in part coordinates so the bounds can be compared
    void AddBakedDetailBounds(Math::BoundingBox& bounds, const SkinGeometry::Mesh& mesh,
        const PreviewOpacity::BakedDetail& detail, const std::vector<size_t>& vertices)
    {
        for (const auto vertex : vertices)
        {
            const auto p = detail.orientation * (mesh.bones[vertex].position - detail.position) / detail.scale;
            auto& lo = bounds.lower;
            auto& hi = bounds.upper;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    }

    void MatchBakedDetailShells(const SkinGeometry::Mesh& mesh, const PreviewOpacity& preview,
        const std::vector<std::vector<size_t>>& components, const std::vector<UINT>& triangleCounts,
        std::vector<size_t>& regions)
    {
        // Spore writes a part's shells in consecutive vertex ranges in the detailed bake
        // Verify the complete source face count and the bind space bounds before taking a group
        std::vector<std::pair<size_t, size_t>> ordered;
        for (size_t i = 0; i < components.size(); ++i)
            if (components[i].size() >= 3 && triangleCounts[i])
                ordered.emplace_back(*std::min_element(components[i].begin(), components[i].end()), i);
        std::sort(ordered.begin(), ordered.end());

        // Cumulative face counts let us search for the end of a shell run with the right total
        std::vector<UINT> faceEnds(1, 0);
        for (const auto& [first, component] : ordered)
            faceEnds.push_back(faceEnds.back() + triangleCounts[component]);

        size_t nextShell = 0;
        for (const auto& detail : preview.bakedDetails)
        {
            if (!detail.sourceTriangles)
                continue;
            const auto extent = detail.bounds.upper - detail.bounds.lower;
            // The baked bounds can include morphs beyond the current pose
            const float maxError = 0.2f * std::max({extent.x, extent.y, extent.z});
            float bestError = maxError;
            size_t bestFirst = ordered.size(), bestEnd = bestFirst;
            for (size_t first = nextShell; first < ordered.size(); ++first)
            {
                const auto target = faceEnds[first] + detail.sourceTriangles;
                const auto end = std::lower_bound(faceEnds.begin() + first + 1, faceEnds.end(), target);
                if (end == faceEnds.end() || *end != target)
                    continue;
                const size_t last = end - faceEnds.begin();
                const auto matches = [&](const auto& shell)
                {
                    const auto region = regions[shell.second];
                    return !region || preview.levels[region] == preview.levels[detail.region];
                };
                if (!std::all_of(ordered.begin() + first, ordered.begin() + last, matches))
                    continue;
                constexpr float infinity = std::numeric_limits<float>::infinity();
                Math::BoundingBox bounds{{infinity, infinity, infinity}, {-infinity, -infinity, -infinity}};
                for (size_t i = first; i < last; ++i)
                    AddBakedDetailBounds(bounds, mesh, detail, components[ordered[i].second]);
                const auto lo = bounds.lower - detail.bounds.lower;
                const auto hi = bounds.upper - detail.bounds.upper;
                const auto error = std::max({std::abs(lo.x), std::abs(lo.y), std::abs(lo.z),
                    std::abs(hi.x), std::abs(hi.y), std::abs(hi.z)});
                // Keep the first equally good group to follow baked part order
                if (error + 0.0001f < bestError)
                {
                    bestFirst = first;
                    bestEnd = last;
                    bestError = error;
                }
            }
            for (size_t i = bestFirst; i < bestEnd; ++i)
                regions[ordered[i].second] = detail.region;
            if (bestEnd > bestFirst)
                nextShell = bestEnd;
        }
    }

    bool NeedsBakedDetailShells(const PreviewOpacity& preview)
    {
        return std::any_of(preview.bakedDetails.begin(), preview.bakedDetails.end(), [&](const auto& detail)
        {
            return detail.sourceTriangles &&
                (preview.levels.front() != fullOpacity || preview.levels[detail.region] != fullOpacity ||
                    detail.inheritsFadedJoint);
        });
    }

    void MatchBakedDetails(SkinGeometry::Mesh& mesh, const PreviewOpacity& preview)
    {
        if (preview.bakedDetails.empty() || (preview.levels.front() == fullOpacity &&
            std::none_of(preview.bakedDetails.begin(), preview.bakedDetails.end(),
                [&](const auto& detail)
                {
                    return preview.levels[detail.region] != fullOpacity || detail.inheritsFadedJoint;
                })))
            return;

        // Baked details can borrow a torso or attachment joint so identify connected shells by geometry
        std::vector<size_t> parents(mesh.bones.size());
        std::iota(parents.begin(), parents.end(), 0);
        const auto root = [&](size_t i)
        {
            while (parents[i] != i)
            {
                parents[i] = parents[parents[i]];
                i = parents[i];
            }
            return i;
        };

        // Weld coincident positions first so duplicated vertices at uv seams stay in the same shell
        std::map<std::array<float, 3>, size_t> positions;
        for (size_t i = 0; i < mesh.bones.size(); ++i)
        {
            const auto& p = mesh.bones[i].position;
            if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
                parents[i] = positions.try_emplace({p.x, p.y, p.z}, i).first->second;
        }

        // Join the roots of the three corners so connected triangles share one component
        const auto first = mesh.range.minVertex;
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const auto base = root(mesh.indices[i] - first);
            parents[root(mesh.indices[i + 1] - first)] = base;
            parents[root(mesh.indices[i + 2] - first)] = base;
        }

        std::vector<std::vector<size_t>> components(parents.size());
        for (const auto& [position, i] : positions)
            components[root(i)].push_back(i);

        std::vector<UINT> triangleCounts(parents.size());
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
            ++triangleCounts[root(mesh.indices[i] - first)];

        std::vector<size_t> regions(parents.size());
        const auto close = [](const Math::Vector3& delta)
        {
            constexpr float tolerance = 0.001f;
            return std::abs(delta.x) <= tolerance && std::abs(delta.y) <= tolerance && std::abs(delta.z) <= tolerance;
        };

        for (size_t i = 0; i < components.size(); ++i)
        {
            const auto& vertices = components[i];
            if (vertices.size() < 3)
                continue;

            // Compare the full bounds in part coordinates to rule out nearby skin and repeated parts
            int matchQuality = 0;
            bool ambiguous = false;
            for (const auto& detail : preview.bakedDetails)
            {
                const auto local = [&](size_t vertex)
                {
                    return detail.orientation * (mesh.bones[vertex].position - detail.position) / detail.scale;
                };
                const auto start = local(vertices.front());
                Math::BoundingBox bounds{start, start};
                AddBakedDetailBounds(bounds, mesh, detail, vertices);
                const auto& lower = bounds.lower;
                const auto& upper = bounds.upper;
                const auto lowerError = lower - detail.bounds.lower;
                const auto upperError = upper - detail.bounds.upper;
                int quality = 3;
                
                if (!close(lowerError) || !close(upperError))
                {
                    if (!detail.sourceTriangles || triangleCounts[i] != detail.sourceTriangles)
                        continue;

                    // The stored bounds can include shapes the part can morph into beyond its current shape
                    // Require the original face count and either a close fit or coverage of the part origin
                    const auto tolerance = (detail.bounds.upper - detail.bounds.lower) * 0.1f;
                    const auto within = [&](const Math::Vector3& error)
                    {
                        return error.x >= -0.001f && error.y >= -0.001f && error.z >= -0.001f &&
                            error.x <= tolerance.x && error.y <= tolerance.y && error.z <= tolerance.z;
                    };

                    const auto containsOrigin = lower.x <= 0.001f && lower.y <= 0.001f && lower.z <= 0.001f &&
                        upper.x >= -0.001f && upper.y >= -0.001f && upper.z >= -0.001f;
                    if ((!within(lowerError) || !within(detail.bounds.upper - upper)) && !containsOrigin)
                        continue;

                    // Prefer the shell centred on the part origin when nested shells both contain it
                    quality = containsOrigin && close((lower + upper) * 0.5f) ? 2 : 1;
                }
                
                if (quality > matchQuality)
                {
                    matchQuality = quality;
                    regions[i] = detail.region;
                    ambiguous = false;
                }
                else if (quality == matchQuality && preview.levels[regions[i]] != preview.levels[detail.region])
                    ambiguous = true;
            }

            // Fall back to bone weights if a tie would change the opacity
            if (ambiguous)
                regions[i] = 0;
        }
        if (NeedsBakedDetailShells(preview))
            MatchBakedDetailShells(mesh, preview, components, triangleCounts, regions);
        mesh.triangleRegions.reserve(mesh.indices.size() / 3);
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
            mesh.triangleRegions.push_back(regions[root(mesh.indices[i] - first)]);
    }

    std::optional<HRESULT> DrawSkinWithOpacity(IDirect3DDevice9* device, const SkinGeometry::DrawRange& range,
        const Anim::anim_cid* animation, const std::vector<size_t>& regions, const std::vector<uint8_t>& levels,
        const std::vector<size_t>& limbGroups, std::vector<SkinGeometry::Mesh>& meshes, size_t boneOffset = 0,
        const PreviewOpacity* preview = nullptr)
    {
        if (levels.empty())
            return std::nullopt;

        SkinGeometry::Mesh drawMesh;
        drawMesh.owner = animation;
        drawMesh.range = range;
        if (FAILED(device->GetStreamSource(0, &drawMesh.vertexBuffer, &drawMesh.offset, &drawMesh.stride)) ||
            !drawMesh.vertexBuffer || FAILED(device->GetIndices(&drawMesh.indexBuffer)) || !drawMesh.indexBuffer)
            return std::nullopt;
        
            // Buffers can be recycled for a new actor so include the owner when reusing the geometry
        if (!meshes.empty() && meshes.front().owner != drawMesh.owner)
            meshes.clear();
        auto cached = std::find_if(meshes.begin(), meshes.end(), [&drawMesh](const auto& entry)
        {
            return entry.vertexBuffer.Get() == drawMesh.vertexBuffer.Get() &&
                entry.indexBuffer.Get() == drawMesh.indexBuffer.Get() && entry.offset == drawMesh.offset &&
                entry.stride == drawMesh.stride && entry.range == drawMesh.range;
        });

        if (cached == meshes.end())
        {
            if (!SkinGeometry::ReadMesh(device, drawMesh))
                return std::nullopt;
            if (preview)
                MatchBakedDetails(drawMesh, *preview);
            if (meshes.size() >= 8)
                meshes.clear();
            meshes.push_back(std::move(drawMesh));
            cached = meshes.end() - 1;
        }

        // The buffers can stay the same when opacity changes, so check the grouping again
        if (!SkinGeometry::GroupTriangles(device, *cached, levels, regions, limbGroups, boneOffset))
            return std::nullopt;
        if (FAILED(device->SetIndices(cached->groupedIndices.Get())))
            return std::nullopt;

        const auto draw = [&](const SkinGeometry::Mesh::OpacityRange& opacityRange)
        {
            return drawIndexed(device, D3DPT_TRIANGLELIST, range.baseVertex, range.minVertex,
                range.vertexCount, opacityRange.firstIndex, opacityRange.triangleCount);
        };
        auto result = cached->solid.triangleCount ? draw(cached->solid) : D3D_OK;
        if (!drawingOpacityShadow && SUCCEEDED(result))
        {
            bool hasDepth = true;
            for (const auto& faded : cached->faded)
                hasDepth &= SUCCEEDED(DrawSurfaceDepth(device, [&] { return draw(faded); }));
            for (const auto& faded : cached->faded)
            {
                result = DrawWithBlend(device, faded.level, [&] { return draw(faded); }, false,
                    hasDepth ? SurfacePass::Color : SurfacePass::None);
                if (FAILED(result))
                    break;
            }
        }
        
        // Later material draws expect Spore's original index order
        device->SetIndices(cached->indexBuffer.Get());
        return result;
    }
}
