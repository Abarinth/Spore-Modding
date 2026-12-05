#define NOMINMAX

#include "OpacityFooter.h"

#include <Spore/BasicIncludes.h>
#include <Spore/Editors/cEditorResource.h>
#include <Spore/IO/IStream.h>

#include "../rendering/SkinGeometry.h"

#include <array>
#include <climits>
#include <cmath>
#include <string>
#include <string_view>

// Legacy footer support for older creatures
// !!! These footers are no longer written !!!
// Current creature opacity travels through native paint records (XML)

namespace OpacityFooter
{
    using SkinGeometry::fullOpacity;
    constexpr std::string_view opacityStartV1 = "\n<!-- CreaturePartOpacity 1 ";
    constexpr std::string_view opacityStartV2 = "\n<!-- CreaturePartOpacity 2 "; // Added preview support
    constexpr std::string_view opacityStartV3 = "\n<!-- CreaturePartOpacity 3 "; // Added support for other editors
    constexpr std::string_view opacityStart = "\n<!-- CreaturePartOpacity 4 "; // Format improvements
    constexpr std::string_view opacityEnd = " -->";

    // Version 4 pads each value to three digits so the reader can locate the footer from the part count
    constexpr size_t opacityDigits = 3;

    namespace
    {
        constexpr uint32_t opacityPaintID = id("CreaturePartOpacity_share_v1");
        constexpr size_t levelsPerPaint = 3;
        constexpr size_t paintIndexBase = 32;
        constexpr size_t maxPaintRecords = paintIndexBase * paintIndexBase * paintIndexBase;
        // Prefer the identity slot, which only contributes where the part has an identity mask
        constexpr std::array paintRegions{4, 3, 2, 1, 0};

        // Round up to include the final record even when it has unused color channels
        size_t PaintRecordCount(size_t levels)
        {
            return (levels + levelsPerPaint - 1) / levelsPerPaint;
        }

        float EncodePaintChannel(size_t value)
        {
            // Encode as an odd byte so rounding down to the previous byte still gives the same decoded value
            return static_cast<float>(2 * value + 1) / 255.0f;
        }

        int DecodePaintChannel(float value, int limit)
        {
            if (!std::isfinite(value) || value < 0.0f || value > 1.0f)
                return -1;
            const int decoded = static_cast<int>(std::lround(value * 255.0f)) / 2;
            return decoded <= limit ? decoded : -1;
        }

        void CopyPaintRecord(Editors::cEditorResourceBlock& block, int from, int to)
        {
            block.paintRegions[to] = block.paintRegions[from];
            block.paintIDs[to] = block.paintIDs[from];
            block.paintColors1[to] = block.paintColors1[from];
            block.paintColors2[to] = block.paintColors2[from];
        }
    }

    bool AddPaintRecords(Editors::cEditorResource& resource, const std::vector<uint8_t>& levels)
    {
        const auto records = PaintRecordCount(levels.size());
        if (levels.size() != resource.mBlocks.size() + 1 || records > maxPaintRecords ||
            std::all_of(levels.begin(), levels.end(), [](uint8_t level) { return level == fullOpacity; }))
            return false;

        size_t record = 0;
        const auto writeRecord = [&](auto& block, int slot, int region)
        {
            block.paintRegions[slot] = region;
            block.paintIDs[slot] = opacityPaintID;
            // Use the first RGB for the record number in base 32
            block.paintColors1[slot] = {EncodePaintChannel(record % paintIndexBase),
                EncodePaintChannel(record / paintIndexBase % paintIndexBase),
                EncodePaintChannel(record / (paintIndexBase * paintIndexBase))};
            const auto channel = [&](size_t component)
            {
                const auto index = record * levelsPerPaint + component;
                return EncodePaintChannel(index < levels.size() ? levels[index] : fullOpacity);
            };
            // Pack three opacity values into the second RGB
            block.paintColors2[slot] = {channel(0), channel(1), channel(2)};
            return ++record == records;
        };
        for (int region : paintRegions)
        {
            // Use free ACP regions first so existing paint entries keep their slot
            for (auto& block : resource.mBlocks)
            {
                if (block.paintListCount < 0 || block.paintListCount >= std::size(block.paintIDs))
                    continue;
                auto* end = block.paintRegions + block.paintListCount;
                if (std::find(block.paintRegions, end, region) != end)
                    continue;
                if (writeRecord(block, block.paintListCount++, region))
                    return true;
            }
        }

        // Spore has eight paint entries per block and ACP uses five regions
        // If every region is painted, put the opacity records before the actual paint
        // ACP keeps the last entry in a region when it bakes the creature
        for (auto& block : resource.mBlocks)
        {
            while (block.paintListCount >= 0 && block.paintListCount < std::size(block.paintIDs))
            {
                for (int i = block.paintListCount++; i > 0; --i)
                    CopyPaintRecord(block, i - 1, i);
                if (writeRecord(block, 0, paintRegions.front()))
                    return true;
            }
        }
        return false;
    }

    std::vector<uint8_t> TakePaintRecords(Editors::cEditorResource& resource)
    {
        const auto levelCount = resource.mBlocks.size() + 1;
        const auto recordCount = PaintRecordCount(levelCount);
        if (recordCount > maxPaintRecords)
            return {};
        std::vector<uint8_t> levels;
        std::vector<bool> seen;
        bool valid = true;
        for (auto& block : resource.mBlocks)
        {
            if (block.paintListCount < 0 || block.paintListCount > std::size(block.paintIDs))
                continue;
            int kept = 0;
            for (int i = 0; i < block.paintListCount; ++i)
            {
                if (block.paintIDs[i] != opacityPaintID)
                {
                    if (kept != i)
                        CopyPaintRecord(block, i, kept);
                    ++kept;
                    continue;
                }
                // Strip our records before Spore or ACP uses the paint
                if (levels.empty())
                {
                    levels.resize(levelCount, fullOpacity);
                    seen.resize(recordCount);
                }
                const auto& index = block.paintColors1[i];
                const int low = DecodePaintChannel(index.r, paintIndexBase - 1);
                const int middle = DecodePaintChannel(index.g, paintIndexBase - 1);
                const int high = DecodePaintChannel(index.b, paintIndexBase - 1);
                const auto& color = block.paintColors2[i];
                const std::array values{DecodePaintChannel(color.r, fullOpacity),
                    DecodePaintChannel(color.g, fullOpacity), DecodePaintChannel(color.b, fullOpacity)};
                if (low < 0 || middle < 0 || high < 0 || std::find(values.begin(), values.end(), -1) != values.end())
                {
                    valid = false;
                    continue;
                }
                const auto record = low + paintIndexBase * (middle + paintIndexBase * high);
                if (record >= recordCount || seen[record])
                {
                    valid = false;
                    continue;
                }
                seen[record] = true;
                const auto first = record * levelsPerPaint;
                std::copy_n(values.begin(), std::min(levelsPerPaint, levelCount - first), levels.begin() + first);
            }
            block.paintListCount = kept;
        }
        // Missing records would leave parts at 100%, so reject an incomplete set
        if (!valid || std::find(seen.begin(), seen.end(), false) != seen.end())
            return {};
        return levels;
    }

    size_t SavedLimbRoot(const Editors::cEditorResource& resource, size_t index)
    {
        const auto& blocks = resource.mBlocks;
        const auto kind = blocks[index].limbType;
        if (kind == Editors::kLimbTypeNA)
            return index;
        
        // Stop at the block count so a cycle in a malformed save cannot loop forever
        for (size_t depth = 0; depth < blocks.size(); ++depth)
        {
            const int parent = blocks[index].parentIndex;
            if (parent < 0 || static_cast<size_t>(parent) >= blocks.size() ||
                blocks[parent].limbType != kind)
                break;
            index = static_cast<size_t>(parent);
        }
        return index;
    }

    std::vector<uint8_t> Read(IO::IStream& stream, const Editors::cEditorResource& resource)
    {
        const auto blockCount = resource.mBlocks.size();
        const auto size = stream.GetSize();
        const int position = stream.GetPosition();
        if (position < 0 || size > INT_MAX)
            return {};

        // Probe the expected tail and restore the position for caller
        const auto readFooter = [&](size_t digits) -> std::string
        {
            const auto length = opacityStart.size() + digits * (1 + blockCount) + opacityEnd.size();
            if (size < length || !stream.SetPosition(static_cast<int>(size - length)))
                return {};
            std::string footer(length, '\0');
            const auto read = stream.Read(footer.data(), length);
            stream.SetPosition(position);
            if (read != static_cast<int>(length) ||
                footer.compare(length - opacityEnd.size(), opacityEnd.size(), opacityEnd) != 0)
                return {};
            return footer;
        };
        
        auto footer = readFooter(opacityDigits);
        std::vector<uint8_t> levels;
        if (footer.compare(0, opacityStart.size(), opacityStart) == 0)
        {
            levels.reserve(1 + blockCount);
            for (size_t i = opacityStart.size(); i < footer.size() - opacityEnd.size(); i += opacityDigits)
            {
                int level = 0;
                for (size_t digit = 0; digit < opacityDigits; ++digit)
                {
                    const char c = footer[i + digit];
                    if (c < '0' || c > '9')
                        return {};
                    level = level * 10 + c - '0';
                }
                if (level > fullOpacity)
                    return {};
                levels.push_back(static_cast<uint8_t>(level));
            }
            return levels;
        }

        // The oldest formats use one character for each ten percent step and colon means 100%
        footer = readFooter(1);
        const bool version1 = footer.compare(0, opacityStartV1.size(), opacityStartV1) == 0;
        const bool version2 = footer.compare(0, opacityStartV2.size(), opacityStartV2) == 0;
        if (!version1 && !version2 && footer.compare(0, opacityStartV3.size(), opacityStartV3) != 0)
            return {};
        levels.reserve(1 + blockCount);
        for (size_t i = opacityStartV3.size(); i < footer.size() - opacityEnd.size(); ++i)
        {
            if (footer[i] < '0' || footer[i] > ':')
                return {};
            levels.push_back(static_cast<uint8_t>(10 * (footer[i] - '0')));
        }
        if (version1 || version2)
        {
            // The old renderer used the root's opacity for the whole limb
            for (size_t i = 0; i < blockCount; ++i)
            {
                const auto kind = resource.mBlocks[i].limbType;
                if (kind == Editors::kLimbTypeMuscle || kind == Editors::kLimbTypeTentacle ||
                    (version1 && kind == Editors::kLimbTypeRigblock && levels[i + 1] == fullOpacity))
                    levels[i + 1] = levels[SavedLimbRoot(resource, i) + 1];
            }
        }
        return levels;
    }

}
