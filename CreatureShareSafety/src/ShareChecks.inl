#pragma once

#include "OfficialResources.inl"

namespace
{
    bool IsOutOfScaleRange(float scale, float minimum, float maximum)
    {
        return !std::isfinite(scale) || scale < minimum - scaleTolerance || scale > maximum + scaleTolerance;
    }

    int ComplexityCopies(const std::vector<const Editors::EditorRigblock*>& rigblocks, const Editors::EditorRigblock& block,
        const PartRules& rules, const Limits& limits)
    {
        // Native complexity validation doubles an unpaired symmetric block, even
        // if a mirrored instance is absent from the serialized rigblock list
        if (!limits.symmetry || rules.vertebra ||
            block.mBooleanAttributes.test(Editors::kEditorRigblockModelIsAsymmetric))
            return 1;
        const auto* partner = block.mpSymmetricRigblock.get();
        if (partner && partner != &block &&
            std::binary_search(rigblocks.begin(), rigblocks.end(), partner, std::less<>{}))
            return 1;
        return 2;
    }

    // The badge shows one reason at a time, can be modified to change the priority of the checks
    Finding CheckCreation(const Editors::cEditor& editor, const Editors::EditorModel& model,
        const EditorProfile& profile)
    {
        // A part found might still be in the stock package that couldn't be opened / loaded
        // Show the check as incomplete until we have the full baseline
        if (!baselineReady)
            return Finding::Unknown;
        if (!model.mbAllBlocksLoaded)
            return Finding::MissingPart;

        // The paint palettes identify the editor family 
        // UFOs use vehicle parts
        const bool isCreature = profile.paintItemsGroup == creaturePaintItemsGroup;
        const uint32_t allowedPartsGroup =
            profile.paintItemsGroup == buildingPaintItemsGroup ? buildingPartsGroup :
            profile.paintItemsGroup == vehiclePaintItemsGroup ? vehiclePartsGroup : 0;
        const auto& limits = LimitsFor(editor, profile);
        std::vector<const Editors::EditorRigblock*> rigblocks;

        // Sort part pointers once so the saved complexity check can find each mirror partner
        if (limits.symmetry)
        {
            rigblocks.reserve(model.mRigblocks.size());
            for (const auto& block : model.mRigblocks)
                rigblocks.push_back(block.get());
            std::sort(rigblocks.begin(), rigblocks.end(), std::less<>{});
        }

        int64_t score = 0;
        int64_t bones = 0;
        int64_t bakedParts = 0;
        int64_t totalParts = 0;
        int64_t editorBakedParts = 0;
        int64_t editorTotalParts = 0;
        float geometry = 0.0f;
        bool hasMouth = false;
        bool uncertain = false;
        Finding partFinding = Finding::Clear;
        for (const auto& block : model.mRigblocks)
        {
            if (!block || !block->mpPropList)
                return Finding::MissingPart;
            const ResourceKey key{block->mInstanceID, propType, block->mGroupID};
            const auto& rules = RulesFor(key);
            if (rules.finding == Finding::CustomPart || rules.finding == Finding::HiddenCellPart)
                return rules.finding;
            if (allowedPartsGroup && key.groupID != allowedPartsGroup)
                return Finding::WrongEditorPart;
            if (rules.finding == Finding::Unknown)
            {
                uncertain = true;
                continue;
            }

            // Ball connector slider bounds do not constrain the saved joint scale
            if (IsOutOfScaleRange(block->size, rules.minScale, rules.maxScale))
                partFinding = Finding::Scale;
            if (partFinding == Finding::Clear && HasCustomTexture(block->mpPropList.get(), rules))
                partFinding = Finding::CustomTexture;
            if (partFinding == Finding::Clear)
            {
                for (const auto& paint : block->mPaints)
                {
                    // !!! IMPORTANT !!!
                    // ACP uses regions 0 through 4 on creature parts!!! Vanilla ignores these
                    // overrides and renders the creature's normal skin, needs to be compatible with ACP
                    constexpr uint32_t lastCreaturePaintRegion = 4;
                    if (isCreature && paint.first <= lastCreaturePaintRegion)
                        continue;
                    const auto finding = CheckPaint(paint.second.mPaintID, profile, limits);
                    if (finding == Finding::CustomPaint)
                    {
                        partFinding = finding;
                        break;
                    }
                    uncertain |= finding == Finding::Unknown;
                }
            }

            // The live editor includes the null tips created for limbs without feet
            // Its complexity calculation doubles only blocks marked for a pending mirror
            constexpr size_t editorMirrorFlag = 0x0F;
            const auto& attributes = block->mBooleanAttributes;
            const bool pendingMirror = limits.symmetry && model.mUsingSymmetry &&
                !rules.vertebra && !attributes.test(Editors::kEditorRigblockModelIsAsymmetric) &&
                attributes.test(editorMirrorFlag) && !block->mpSymmetricRigblock;
            
                const int editorCopies = pendingMirror ? 2 : 1;
            editorTotalParts += editorCopies;
            if (rules.bakeLevel != 2)
                editorBakedParts += editorCopies;

            // Saved counts exclude the editor's placeholder limb tips and use saved symmetry rules
            if (!rules.nullBlock)
            {
                const int copies = ComplexityCopies(rigblocks, *block, rules, limits);
                score += static_cast<int64_t>(rules.score) * copies;
                bones += static_cast<int64_t>(rules.bones) * copies;
                if (rules.bakeLevel != 2)
                    bakedParts += copies;
                totalParts += copies;
                // Spore computes and caches this geometric cost when it loads the part
                if (limits.geometry > 0.0f)
                    geometry += block->field_5F4 * copies;
            }
            hasMouth |= rules.mouth;
        }

        // Report a specific part problem before checking paint and the whole creations limits
        if (partFinding != Finding::Clear)
            return partFinding;

        if (isCreature)
            for (const auto paint : model.mSkinEffectIDs)
            {
                const auto finding = CheckPaint(paint, profile, limits);
                if (finding == Finding::CustomPaint)
                    return finding;
                uncertain |= finding == Finding::Unknown;
            }

        // A creation can exceed a part limit in either the live editor or the saved model
        if (limits.bakedParts >= 0 && (bakedParts > limits.bakedParts || editorBakedParts > limits.bakedParts))
            return Finding::BakedParts;

        if (limits.score >= 0 && score > limits.score)
            return Finding::Complexity;

        if (limits.bones >= 0 && bones > limits.bones)
            return Finding::Bones;

        if (limits.totalParts >= 0 && (totalParts > limits.totalParts || editorTotalParts > limits.totalParts))
            return Finding::TotalParts;

        if (limits.geometry > 0.0f && geometry > limits.geometry)
            return Finding::Geometry;

        const bool incomplete = uncertain || limits.score < 0 || !std::isfinite(geometry);

        if (!incomplete && isCreature && !hasMouth)
            return Finding::Mouth;

        if (model.mAcceptedName.find_first_not_of(u" \t\r\n") == eastl::string16::npos)
            return Finding::Name;

        return incomplete ? Finding::Unknown : Finding::Clear;
    }
}
