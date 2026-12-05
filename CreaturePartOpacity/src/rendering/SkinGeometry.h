#pragma once

#include <Spore/MathUtils.h>
#include <d3d9.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace SkinGeometry
{
    using Microsoft::WRL::ComPtr;
    constexpr int fullOpacity = 100;

    struct VertexBones
    {
        Math::Vector3 position;
        std::array<uint8_t, 4> indices;
        std::array<uint8_t, 4> weights;
    };

    struct DrawRange
    {
        INT baseVertex;
        UINT minVertex;
        UINT vertexCount;
        UINT firstIndex;
        UINT triangleCount;

        bool operator==(const DrawRange& other) const
        {
            return baseVertex == other.baseVertex && minVertex == other.minVertex &&
                vertexCount == other.vertexCount && firstIndex == other.firstIndex &&
                triangleCount == other.triangleCount;
        }
    };

    struct Mesh
    {
        struct OpacityRange
        {
            int level;
            UINT firstIndex;
            UINT triangleCount;
        };

        const void* owner = nullptr;
        ComPtr<IDirect3DVertexBuffer9> vertexBuffer;
        ComPtr<IDirect3DIndexBuffer9> indexBuffer;
        DrawRange range{};
        UINT offset = 0;
        UINT stride = 0;
        std::vector<VertexBones> bones;
        std::vector<uint32_t> indices;
        std::vector<uint8_t> levels;
        std::vector<size_t> regions;
        std::vector<size_t> limbGroups;
        std::vector<size_t> triangleRegions;
        size_t boneOffset = 0;
        ComPtr<IDirect3DIndexBuffer9> groupedIndices;
        OpacityRange solid{fullOpacity, 0, 0};
        std::vector<OpacityRange> faded;
    };

    inline bool ReadVertices(Mesh& mesh, UINT positionOffset, UINT jointOffset, UINT weightOffset)
    {
        const auto& draw = mesh.range;
        const auto firstVertex = static_cast<int64_t>(draw.baseVertex) + draw.minVertex;
        if (firstVertex < 0 || !draw.vertexCount || !mesh.stride ||
            positionOffset + sizeof(Math::Vector3) > mesh.stride || jointOffset + 4 > mesh.stride ||
            weightOffset + 4 > mesh.stride)
            return false;

        // Creatures with many parts (many vertices) can exceed the vertex range of a 16 bit index buffer
        // One tested creature had more than 65k vertices!!!
        // Validate against the actual buffer size so a valid mesh does not draw fully opaque
        D3DVERTEXBUFFER_DESC description{};
        if (FAILED(mesh.vertexBuffer->GetDesc(&description)) || mesh.offset > description.Size)
            return false;
        const auto capacity = (description.Size - mesh.offset) / mesh.stride;
        if (firstVertex > capacity || draw.vertexCount > capacity - firstVertex)
            return false;

        void* mapped = nullptr;
        mesh.bones.resize(draw.vertexCount);
        if (FAILED(mesh.vertexBuffer->Lock(mesh.offset + static_cast<UINT>(firstVertex) * mesh.stride,
            draw.vertexCount * mesh.stride, &mapped, D3DLOCK_READONLY)))
            return false;
        auto* vertex = static_cast<const unsigned char*>(mapped);
        for (auto& item : mesh.bones)
        {
            std::memcpy(&item.position, vertex + positionOffset, sizeof(item.position));
            std::memcpy(item.indices.data(), vertex + jointOffset, item.indices.size());
            std::memcpy(item.weights.data(), vertex + weightOffset, item.weights.size());
            vertex += mesh.stride;
        }
        mesh.vertexBuffer->Unlock();
        return true;
    }

    inline bool ReadIndices(Mesh& mesh)
    {
        const auto& draw = mesh.range;
        if (!draw.triangleCount)
            return false;

        // Read the active draw range once per mesh because RenderWare releases its staging copy after upload
        void* mapped = nullptr;

        D3DINDEXBUFFER_DESC description{};
        if (FAILED(mesh.indexBuffer->GetDesc(&description)) ||
            (description.Format != D3DFMT_INDEX16 && description.Format != D3DFMT_INDEX32))
            return false;
        const UINT indexSize = description.Format == D3DFMT_INDEX16 ? 2 : 4;
        const auto capacity = description.Size / indexSize;
        if (draw.firstIndex > capacity || draw.triangleCount > (capacity - draw.firstIndex) / 3)
            return false;
        const UINT indexCount = draw.triangleCount * 3;
        mesh.indices.resize(indexCount);
        if (FAILED(mesh.indexBuffer->Lock(draw.firstIndex * indexSize, indexCount * indexSize,
            &mapped, D3DLOCK_READONLY)))
            return false;
        if (indexSize == 2)
        {
            const auto* source = static_cast<const uint16_t*>(mapped);
            std::copy_n(source, indexCount, mesh.indices.begin());
        }
        else
        {
            std::memcpy(mesh.indices.data(), mapped, indexCount * indexSize);
        }
        mesh.indexBuffer->Unlock();
        return std::all_of(mesh.indices.begin(), mesh.indices.end(), [&](const auto i)
        {
            return i >= draw.minVertex && i - draw.minVertex < draw.vertexCount;
        });
    }

    inline bool ReadMesh(IDirect3DDevice9* device, Mesh& mesh)
    {
        ComPtr<IDirect3DVertexDeclaration9> declaration;
        if (FAILED(device->GetVertexDeclaration(&declaration)) || !declaration)
            return false;
        std::array<D3DVERTEXELEMENT9, MAXD3DDECLLENGTH + 1> elements{};
        UINT count = static_cast<UINT>(elements.size());
        if (FAILED(declaration->GetDeclaration(elements.data(), &count)))
            return false;

        const auto end = elements.begin() + count;

        // Use the active declaration since different bakes can place skin attributes at different offsets
        const auto attribute = [&](BYTE usage, BYTE type)
        {
            return std::find_if(elements.begin(), end, [&](const auto& element)
            {
                return element.Stream == 0 && element.UsageIndex == 0 && element.Usage == usage &&
                    element.Type == type && element.Offset + 4u <= mesh.stride;
            });
        };
        const auto joints = attribute(D3DDECLUSAGE_BLENDINDICES, D3DDECLTYPE_UBYTE4);
        const auto weights = attribute(D3DDECLUSAGE_BLENDWEIGHT, D3DDECLTYPE_UBYTE4N);
        const auto position = attribute(D3DDECLUSAGE_POSITION, D3DDECLTYPE_FLOAT3);
        return joints != end && weights != end && position != end &&
            ReadVertices(mesh, position->Offset, joints->Offset, weights->Offset) && ReadIndices(mesh);
    }

    // The skin shader addresses three float registers per joint
    inline size_t JointSlot(uint8_t index) { return index / 3; }

    class TriangleInfluence
    {
    public:
        explicit TriangleInfluence(const std::vector<size_t>& groups)
            : groups(groups), regionWeights(groups.size()), groupWeights(groups.size()) {}

        void AddVertex(const VertexBones& vertex, const std::vector<size_t>& regions, size_t boneOffset = 0)
        {
            for (size_t j = 0; j < vertex.indices.size(); ++j)
            {
                const unsigned weight = vertex.weights[j];
                if (!weight)
                    continue;
                const auto slot = boneOffset + JointSlot(vertex.indices[j]);
                const auto region = slot < regions.size() ? regions[slot] : 0;
                if (!regionWeights[region])
                    touched[count++] = region;
                regionWeights[region] += weight;
                groupWeights[groups[region]] += weight;
            }
        }

        size_t TakeDominantRegion()
        {
            // Keep the whole limb's coverage at the torso seam, then pick a
            // single segment within the winning limb
            size_t group = 0;
            for (size_t i = 0; i < count; ++i)
            {
                const auto candidate = groups[touched[i]];
                if (groupWeights[candidate] > groupWeights[group] ||
                    (groupWeights[candidate] == groupWeights[group] && candidate < group))
                    group = candidate;
            }
            size_t region = 0;
            unsigned weight = 0;
            for (size_t i = 0; i < count; ++i)
            {
                const auto candidate = touched[i];
                if (groups[candidate] == group && (regionWeights[candidate] > weight ||
                    (regionWeights[candidate] == weight && candidate < region)))
                {
                    region = candidate;
                    weight = regionWeights[candidate];
                }
                regionWeights[candidate] = 0;
                groupWeights[groups[candidate]] = 0;
            }
            count = 0;
            return region;
        }

    private:
        const std::vector<size_t>& groups;
        std::vector<unsigned> regionWeights;
        std::vector<unsigned> groupWeights;
        // Three corners with up to four bone weights each
        std::array<size_t, 12> touched{};
        size_t count = 0;
    };

    inline bool GroupTriangles(IDirect3DDevice9* device, Mesh& mesh, const std::vector<uint8_t>& levels,
        const std::vector<size_t>& regions, const std::vector<size_t>& limbGroups, size_t boneOffset = 0)
    {
        if (mesh.groupedIndices && mesh.levels == levels && mesh.regions == regions &&
            mesh.limbGroups == limbGroups && mesh.boneOffset == boneOffset)
            return true;
        if (mesh.indices.size() > UINT32_MAX / sizeof(uint32_t))
            return false;
        std::array<std::vector<uint32_t>, fullOpacity + 1> buckets;
        const auto minVertex = mesh.range.minVertex;
        TriangleInfluence influence(limbGroups);
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            // Use the part match if we have one, otherwise let the bone weights decide
            auto region = mesh.triangleRegions.empty() ? 0 : mesh.triangleRegions[i / 3];
            if (!region)
            {
                for (size_t corner = 0; corner < 3; ++corner)
                    influence.AddVertex(mesh.bones[mesh.indices[i + corner] - minVertex], regions, boneOffset);
                region = influence.TakeDominantRegion();
            }
            auto& bucket = buckets[levels[region]];
            bucket.insert(bucket.end(), mesh.indices.begin() + i, mesh.indices.begin() + i + 3);
        }
        
        // Reorder indices by opacity so each level can draw without replacing the vertex stream
        const auto byteCount = static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t));
        mesh.faded.reserve(std::min(levels.size(), static_cast<size_t>(fullOpacity - 1)));
        ComPtr<IDirect3DIndexBuffer9> result;
        if (FAILED(device->CreateIndexBuffer(byteCount, D3DUSAGE_WRITEONLY, D3DFMT_INDEX32,
            D3DPOOL_MANAGED, &result, nullptr)))
            return false;
        void* mapped = nullptr;
        if (FAILED(result->Lock(0, byteCount, &mapped, 0)))
            return false;
        auto* firstIndex = static_cast<uint32_t*>(mapped);

        // Keep zero opacity indices in the buffer but omit their draw range so they never write depth
        auto* destination = std::copy(buckets[0].begin(), buckets[0].end(), firstIndex);
        mesh.solid = {fullOpacity, 0, 0};
        mesh.faded.clear();
        for (int level = 1; level <= fullOpacity; ++level)
        {
            const auto& bucket = buckets[level];
            if (bucket.empty())
                continue;
            const Mesh::OpacityRange range{level, static_cast<UINT>(destination - firstIndex),
                static_cast<UINT>(bucket.size() / 3)};
            if (level == fullOpacity)
                mesh.solid = range;
            else
                mesh.faded.push_back(range);
            destination = std::copy(bucket.begin(), bucket.end(), destination);
        }
        result->Unlock();
        mesh.levels = levels;
        mesh.regions = regions;
        mesh.limbGroups = limbGroups;
        mesh.boneOffset = boneOffset;
        mesh.groupedIndices = std::move(result);
        return true;
    }
}
