#pragma once

#include <cstdint>

namespace Editors { class cEditor; class EditorModel; }

namespace CreatureShareSafety
{
    // Unknown means a check could not finish and Clear means the available checks passed
    enum class Finding : uint8_t
    {
        Clear, Unknown, MissingPart, CustomPart, WrongEditorPart, HiddenCellPart, Scale, CustomPaint, CustomTexture,
        Complexity, Bones, BakedParts, TotalParts, Geometry, Mouth, Name
    };

    bool HasEditorProfile(uint32_t modelType);
    Finding EvaluateCreation(const Editors::cEditor& editor, const Editors::EditorModel& model);
    void UpdateBadge();
    void CloseBadge();
}
