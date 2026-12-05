#pragma once

#include <Spore/CommonIDs.h>
#include <Spore/Editors/Editor.h>

inline bool IsEditingCreature(Editors::cEditor& editor)
{
    // Camera state is preserved only in editors with a creature animation world
    if (!editor.GetAnimWorld())
        return false;
    if (editor.mCurrentCreatureID > 0)
        return true;

    // Part edits seem to tear down the animated actor while the same model stays loaded
    const auto* model = editor.GetEditorModel();
    return model && model->mModelType == kCreature;
}
