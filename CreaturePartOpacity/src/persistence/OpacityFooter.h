#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Editors { class cEditorResource; }
namespace IO { class IStream; }

namespace OpacityFooter
{
    // Find the first segment of the same limb in the saved part hierarchy
    size_t SavedLimbRoot(const Editors::cEditorResource& resource, size_t index);

    // Read the old opacity comment at the end of a save
    std::vector<uint8_t> Read(IO::IStream& stream, const Editors::cEditorResource& resource);

    // Use a save copy here since running out of paint slots can leave it partially written
    bool AddPaintRecords(Editors::cEditorResource& resource, const std::vector<uint8_t>& levels);

    // Strip our paint records even if we can't recover the opacity
    std::vector<uint8_t> TakePaintRecords(Editors::cEditorResource& resource);
}
