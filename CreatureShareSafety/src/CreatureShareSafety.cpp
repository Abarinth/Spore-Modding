#include "OfficialResources.inl"
#include "ShareChecks.inl"

namespace
{
    const EditorProfile* FindProfile(uint32_t modelType)
    {
        const auto* profile = std::find_if(std::begin(editorProfiles), std::end(editorProfiles),
            [modelType](const EditorProfile& entry) { return entry.modelType == modelType; });
        return profile == std::end(editorProfiles) ? nullptr : profile;
    }

    UpdateMessageListenerPtr updateListener;

    void Install()
    {
        updateListener = App::AddUpdateFunction(CreatureShareSafety::UpdateBadge);
        ModAPI::Log("CreatureShareSafety: SETUP COMPLETE : editor update listener registered");
    }

    void Dispose()
    {
        App::RemoveUpdateFunction(updateListener);
        CreatureShareSafety::CloseBadge();
        officialPackages.clear();
    }
}

bool CreatureShareSafety::HasEditorProfile(uint32_t modelType)
{
    return FindProfile(modelType) != nullptr;
}

CreatureShareSafety::Finding CreatureShareSafety::EvaluateCreation(const Editors::cEditor& editor,
    const Editors::EditorModel& model)
{
    const auto* profile = FindProfile(model.mModelType);
    if (!profile)
        return Finding::Unknown;
        
    // Wait for the first supported editor before opening the official content baseline
    if (!baselineAttempted)
        OpenOfficialPackages();
    return CheckCreation(editor, model, *profile);
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        ModAPI::AddPostInitFunction(Install);
        ModAPI::AddDisposeFunction(Dispose);
    }
    return TRUE;
}
