#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace PreviewMeshGeometry
{
    // Compare the saved position bits when matching triangles split by paint material
    using Position = std::array<uint32_t, 3>;
    using Triangle = std::array<Position, 3>;
    using Mesh = std::vector<Triangle>;

    class Reader
    {
    public:
        explicit Reader(const std::vector<uint8_t>& bytes) : bytes(bytes) {}

        const uint8_t* Take(size_t count)
        {
            if (count > bytes.size() - offset)
            {
                failed = true;
                return nullptr;
            }
            const auto* value = bytes.data() + offset;
            offset += count;
            return value;
        }

        // Read a 32-bit word from the byte stream, little endian order
        uint32_t Word()
        {
            uint32_t value = 0;
            if (const auto* source = Take(sizeof(value)))
                std::memcpy(&value, source, sizeof(value));
            return value;
        }

        bool Failed() const { return failed; }
        bool AtEnd() const { return !failed && offset == bytes.size(); }

    private:
        const std::vector<uint8_t>& bytes;
        size_t offset = 0;
        bool failed = false;
    };

    struct IndexBuffer { const uint8_t* data; uint32_t count; uint32_t width; };
    struct VertexBuffer { const uint8_t* data; uint32_t count; uint32_t stride; uint32_t position; };

    inline uint32_t ReadBuffers(Reader& reader, std::vector<IndexBuffer>& indices,
        std::vector<VertexBuffer>& vertices)
    {
        // Version 9 is the model layout understood by both the geometry and palette readers
        if (reader.Word() != 9)
            return {};

        const auto* keys = reader.Take(4);
        if (!keys)
            return {};

        // The resource key count uses big endian order while word (no not microsoft word IT'S ABOVE) reads
        const uint32_t keyCount = (uint32_t(keys[0]) << 24) | (uint32_t(keys[1]) << 16) |
            (uint32_t(keys[2]) << 8) | keys[3];

        // Skip the three 32 bit identifiers in each resource key to reach the mesh table
        if (keyCount > 4096 || !reader.Take(keyCount * 12u))
            return {};
        const auto meshCount = reader.Word();

        // The model bounds contain two vectors and a radius
        if (!meshCount || meshCount > 1024 || !reader.Take(28))
            return {};

        const auto indexCount = reader.Word();
        if (indexCount > meshCount)
            return {};
        for (uint32_t i = 0; i < indexCount; ++i)
        {
            constexpr uint32_t triangleList = 4;
            if (reader.Word() != triangleList)
                return {};
            const auto count = reader.Word();
            const auto bits = reader.Word();
            const auto size = reader.Word();
            const auto width = bits / 8;
            if ((bits != 16 && bits != 32) || count % 3 || count != size / width || size % width)
                return {};
            const auto* data = reader.Take(size);
            if (!data)
                return {};
            indices.push_back({data, count, width});
        }

        // Find the position offset in each declaration before reading the vertex buffers
        constexpr uint32_t missingPosition = UINT32_MAX;
        std::vector<uint32_t> positionOffsets;
        const auto formatCount = reader.Word();
        if (formatCount > 1024)
            return {};
        for (uint32_t i = 0; i < formatCount; ++i)
        {
            const auto elementCount = reader.Word();
            if (elementCount > 64)
                return {};
            uint32_t offset = missingPosition;
            for (uint32_t j = 0; j < elementCount; ++j)
            {
                const auto* element = reader.Take(12);
                if (!element)
                    return {};
                uint32_t semantic;
                std::memcpy(&semantic, element + 8, sizeof(semantic));
                if (element[0] == 0 && element[1] == 0 && element[4] == 2 && semantic == 0)
                    offset = uint32_t(element[2]) | (uint32_t(element[3]) << 8);
            }
            positionOffsets.push_back(offset);
        }

        // Each vertex buffer gives a declaration index and a byte size from which we get its stride
        const auto vertexCount = reader.Word();
        if (vertexCount > meshCount)
            return {};
        for (uint32_t i = 0; i < vertexCount; ++i)
        {
            const auto format = reader.Word();
            const auto count = reader.Word();
            const auto size = reader.Word();
            if (!count || size % count || format >= positionOffsets.size())
                return {};
            const auto stride = size / count;
            const auto position = positionOffsets[format];
            if (position == missingPosition || stride < sizeof(Position) || position > stride - sizeof(Position))
                return {};
            const auto* data = reader.Take(size);
            if (!data)
                return {};
            vertices.push_back({data, count, stride, position});
        }
        return meshCount;
    }

    inline std::vector<Mesh> Read(const std::vector<uint8_t>& bytes)
    {
        Reader reader(bytes);
        std::vector<IndexBuffer> indices;
        std::vector<VertexBuffer> vertices;
        const auto meshCount = ReadBuffers(reader, indices, vertices);
        std::vector<Mesh> result;
        size_t totalTriangles = 0;
        for (uint32_t i = 0; i < meshCount; ++i)
        {
            const auto index = reader.Word();
            const auto vertex = reader.Word();
            if (reader.Failed() || index >= indices.size() || vertex >= vertices.size())
                return {};
            const auto& ib = indices[index];
            const auto& vb = vertices[vertex];
            totalTriangles += ib.count / 3;

            // Use the normal draw if the mesh is too big to match on the cpu
            if (ib.count > 300000 || totalTriangles > 500000)
                return {};

            auto& mesh = result.emplace_back();
            mesh.reserve(ib.count / 3);
            for (uint32_t j = 0; j < ib.count; j += 3)
            {
                Triangle triangle{};
                for (uint32_t corner = 0; corner < 3; ++corner)
                {
                    uint32_t vertexIndex = 0;
                    std::memcpy(&vertexIndex, ib.data + (j + corner) * ib.width, ib.width);
                    if (vertexIndex >= vb.count)
                        return {};
                    auto& position = triangle[corner];
                    std::memcpy(position.data(), vb.data + vertexIndex * vb.stride + vb.position, sizeof(position));

                    // Fold negative zero into positive zero before comparing position bits
                    for (auto& axis : position)
                        if (axis == 0x80000000u)
                            axis = 0;
                }

                // Paint material groups can reorder faces and renumber vertices
                // Sort the three positions so reordered corners still match across materials
                std::sort(triangle.begin(), triangle.end());
                mesh.push_back(triangle);
            }
        }
        return result;
    }

    struct AttachmentBones { uint32_t instance, count; };
    struct BonePalette
    {
        size_t bodyCount = 0;
        std::vector<AttachmentBones> attachments;
    };

    inline BonePalette ReadBonePalette(const std::vector<uint8_t>& bytes, size_t expectedBones)
    {
        Reader reader(bytes);
        std::vector<IndexBuffer> indices;
        std::vector<VertexBuffer> vertices;
        const auto meshes = ReadBuffers(reader, indices, vertices);

        if (!meshes || !reader.Take(meshes * 12u) || reader.Word() != 0)
            return {};

        // Skip only material fields whose sizes are known so the palette starts at the right offset
        const auto materials = reader.Word();
        if (materials > 1024)
            return {};
        for (uint32_t i = 0; i < materials; ++i)
        {
            if (!reader.Word())
                continue;
            const auto fields = reader.Word();
            if (fields > 64)
                return {};
            for (uint32_t j = 0; j < fields; ++j)
            {
                switch (reader.Word())
                {
                case 0x20D: // Texture bindings
                {
                    const auto textures = reader.Word();
                    if (textures > 64 || !reader.Take(textures * 24u))
                        return {};
                    break;
                }
                case 0x210: // Material constants
                    if (!reader.Take(20))
                        return {};
                    break;
                case 0x218:
                    break;
                default:
                    return {};
                }
            }
        }

        // Each draw gives a first bone and a count into the concatenated palette
        const auto ranges = reader.Word();
        if (ranges != meshes)
            return {};
        size_t paletteEnd = 0;
        for (uint32_t i = 0; i < ranges; ++i)
        {
            const auto first = reader.Word();
            const auto count = reader.Word();
            if (first != paletteEnd || count > expectedBones - paletteEnd)
                return {};
            paletteEnd += count;
        }
        const auto slots = reader.Word();
        if (paletteEnd != expectedBones || !slots || slots > 1024)
            return {};

        BonePalette palette;
        size_t total = 0;
        for (uint32_t i = 0; i < slots; ++i)
        {
            // Two placement transforms precede the bone count and source model key
            if (!reader.Take(0x70))
                return {};
            const auto count = reader.Word();
            const auto instance = reader.Word();
            const auto type = reader.Word();
            reader.Word(); // Source model group
            const auto hasSkeleton = reader.Word();
            
            // The body slot counts its joints directly and attachments can append their own skeleton
            if (i == 0)
            {
                if (!count || count > expectedBones || hasSkeleton || instance != UINT32_MAX)
                    return {};
                palette.bodyCount = total = count;
            }
            else if (hasSkeleton == 1 && count == UINT32_MAX && type == 0x2F4E681B)
            {
                const auto bones = reader.Word();
                // Version 9 stores each bone in 160 bytes and we only need the attachment's joint count
                if (!bones || bones > expectedBones - total || !reader.Take(bones * 0xA0u))
                    return {};
                total += bones;
                palette.attachments.push_back({instance, bones});
            }
            else if (hasSkeleton || count || instance != UINT32_MAX)
                return {};
        }
        return total == expectedBones && reader.Take(12) && reader.AtEnd() ? std::move(palette) : BonePalette{};
    }
}
