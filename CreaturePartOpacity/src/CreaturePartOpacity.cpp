#include "OpacityState.inl"
#include "editor/EditorParts.inl"
#include "rendering/ModelWorldRendering.inl"
#include "rendering/SkinRendering.inl"
#include "rendering/MeshDrawHooks.inl"
#include "rendering/PreviewMeshes.inl"
#include "editor/OpacityBrush.inl"
#include "editor/EditorLifecycle.inl"
#include "persistence/OpacitySave.inl"
#include "rendering/SavedModelOpacity.inl"

namespace
{
    bool HookAttached(const char* name, LONG result)
    {
        if (result == NO_ERROR)
            return true;
        ModAPI::Log("CreaturePartOpacity: failed to attach %s (Detours error %ld)", name, result);
        return false;
    }

    template<class Target, class Replacement>
    bool AttachHook(const char* name, Target& target, Replacement replacement)
    {
        return HookAttached(name, DetourAttach(reinterpret_cast<void**>(&target), reinterpret_cast<void*>(replacement)));
    }

    template<class Attach>
    bool InstallHooks(const char* group, Attach attach)
    {
        // Roll back the whole group if any hook fails to attach
        auto result = DetourTransactionBegin();
        if (result != NO_ERROR)
        {
            ModAPI::Log("CreaturePartOpacity: could not begin %s hook transaction (Detours error %ld)", group, result);
            return false;
        }
        result = DetourUpdateThread(GetCurrentThread());
        if (result != NO_ERROR || !attach())
        {
            DetourTransactionAbort();
            if (result != NO_ERROR)
                ModAPI::Log("CreaturePartOpacity: %s hook thread update failed (Detours error %ld)", group, result);
            ModAPI::Log("CreaturePartOpacity: %s hooks rolled back", group);
            return false;
        }
        result = DetourTransactionCommit();
        if (result == NO_ERROR)
            ModAPI::Log("CreaturePartOpacity: %s hooks installed", group);
        else
            ModAPI::Log("CreaturePartOpacity: %s hook commit failed (Detours error %ld)", group, result);
        return result == NO_ERROR;
    }

    bool InstallEditorHooks()
    {
        auto* device = Graphics::RenderUtils::GetDevice();
        if (!device)
        {
            ModAPI::Log("CreaturePartOpacity: Direct3D device unavailable");
            return false;
        }

        // The depth pass must disable writes to every color target the device can mask
        D3DCAPS9 caps{};
        if (SUCCEEDED(device->GetDeviceCaps(&caps)) &&
            (caps.PrimitiveMiscCaps & D3DPMISCCAPS_INDEPENDENTWRITEMASKS))
            colorTargetCount = std::clamp(caps.NumSimultaneousRTs, DWORD{1}, DWORD{4});
        
        // Take the draw methods from the device Spore actually created
        const auto deviceVtable = *reinterpret_cast<void***>(device);
        drawPrimitive = reinterpret_cast<DrawPrimitive>(deviceVtable[81]);
        drawIndexed = reinterpret_cast<DeviceDraw>(deviceVtable[82]);
        drawPrimitiveUp = reinterpret_cast<DrawPrimitiveUp>(deviceVtable[83]);
        drawIndexedUp = reinterpret_cast<DrawIndexedUp>(deviceVtable[84]);
        editorTargets = NativeHooks::GetEditor();
        drawPart = reinterpret_cast<PartDraw>(editorTargets.partDraw);
        drawModel = reinterpret_cast<ModelDraw>(editorTargets.modelDraw);
        drawModelList = reinterpret_cast<ModelListDraw>(editorTargets.modelListDraw);
        drawModelWorld = reinterpret_cast<ModelWorldDraw>(editorTargets.modelWorldDraw);
        renderMesh = reinterpret_cast<MeshRender>(GetAddress(RenderWare::Mesh, Render));
        destroyEditorResource = reinterpret_cast<DestroyResource>(editorTargets.destroyEditorResource);

        return InstallHooks("editor", [] {
            return AttachHook("DrawIndexedPrimitive", drawIndexed, DrawWithOpacity) &&
                AttachHook("DrawPrimitive", drawPrimitive, DrawNonindexedWithOpacity) &&
                AttachHook("DrawPrimitiveUP", drawPrimitiveUp, DrawImmediateWithOpacity) &&
                AttachHook("DrawIndexedPrimitiveUP", drawIndexedUp, DrawImmediateIndexedWithOpacity) &&
                AttachHook("partDraw", drawPart, DrawEditorPart) &&
                AttachHook("modelDraw", drawModel, DrawDynamicModel) &&
                AttachHook("modelListDraw", drawModelList, DrawEditorModelList) &&
                AttachHook("modelWorldDraw", drawModelWorld, DrawEditorModelWorld) &&
                AttachHook("Mesh::Render", renderMesh, RenderBatchedMesh) &&
                HookAttached("cEditor::OnKeyDown", attach_detour(EditorKeyDown, Editors::cEditor, OnKeyDown)) &&
                HookAttached("cEditor::OnMouseDown", attach_detour(OpacityBrushMouseDown, Editors::cEditor, OnMouseDown)) &&
                HookAttached("cEditor::OnMouseUp", attach_detour(OpacityBrushMouseUp, Editors::cEditor, OnMouseUp)) &&
                HookAttached("EditorModel::Save", EditorModelSave::attach(GetAddress(Editors::EditorModel, Save))) &&
                HookAttached("EditorModel::Load", EditorModelLoad::attach(GetAddress(Editors::EditorModel, Load))) &&
                HookAttached("cloneRigblock", CloneRigblock::attach(editorTargets.cloneRigblock)) &&
                HookAttached("readEditorResource", ReadEditorResource::attach(editorTargets.readEditorResource)) &&
                HookAttached("writeEditorResource", WriteEditorResource::attach(editorTargets.writeEditorResource)) &&
                AttachHook("destroyEditorResource", destroyEditorResource, DestroyEditorResource) &&
                HookAttached("cEditor::Update", attach_detour(EditorUpdate, Editors::cEditor, Update)) &&
                HookAttached("cEditor::OnExit", attach_detour(EditorExit, Editors::cEditor, OnExit));
        });
    }

    bool InstallPreviewHooks()
    {
        const auto targets = NativeHooks::GetPreview();
        loadPreview = reinterpret_cast<PreviewLoad>(targets.load);
        loadBuilderPreview = reinterpret_cast<BuilderPreviewLoad>(targets.loadBuilder);
        unloadPreview = reinterpret_cast<PreviewUnload>(targets.unload);
        drawPreviewScene = reinterpret_cast<PreviewSceneDraw>(targets.drawScene);

        return InstallHooks("preview", [] {
            return AttachHook("previewLoad", loadPreview, LoadPreview) &&
                AttachHook("builderPreviewLoad", loadBuilderPreview, LoadBuilderPreview) &&
                AttachHook("previewUnload", unloadPreview, UnloadPreview) &&
                AttachHook("previewSceneDraw", drawPreviewScene, DrawPreviewScene);
        });
    }

    unsigned InstallRuntimeHooks()
    {
        const auto targets = NativeHooks::GetRuntime();
        createRuntimeModel = reinterpret_cast<RuntimeModelCreate>(targets.createModel);
        deleteRuntimeModel = reinterpret_cast<RuntimeModelDelete>(targets.deleteModel);
        // Both kinds of opacity use model deletion to drop bindings before the game recycles a model
        // Install the ship hooks first so a missing creature loader cannot disable them
        if (!InstallHooks("live model", [] {
            return AttachHook("runtimeModelCreate", createRuntimeModel, CreateRuntimeModel) &&
                AttachHook("runtimeModelDelete", deleteRuntimeModel, DeleteRuntimeModel);
        }))
            return 0;

        unsigned installed = 1;
        loadRuntimeCreature = reinterpret_cast<RuntimeCreatureLoad>(targets.loadCreature);
        installed += InstallHooks("live creature", [] {
            return AttachHook("runtimeCreatureLoad", loadRuntimeCreature, LoadRuntimeCreature);
        });
        loadRuntimeBakedCreature = reinterpret_cast<RuntimeBakedCreatureLoad>(targets.loadBakedCreature);
        installed += InstallHooks("live baked creature", [] {
            return AttachHook("runtimeBakedCreatureLoad", loadRuntimeBakedCreature, LoadRuntimeBakedCreature);
        });
        return installed;
    }

    void Install()
    {
        ModAPI::Log("CreaturePartOpacity: mapping hook targets");
        unsigned installed = 0;
        // Preview and runtime models still need the draw hooks installed by the editor group
        if (InstallEditorHooks())
        {
            installed = 1;
            installed += InstallPreviewHooks();
            installed += InstallRuntimeHooks();
            creationCopyReturn = NativeHooks::GetCreationCopyReturn();
            if (auto* resources = Resource::IResourceManager::Get())
            {
                // Use the same GetPrivateResource slot as the verified native captain copy call
                const auto vtable = *reinterpret_cast<void***>(resources);
                readPrivateResource = reinterpret_cast<ReadPrivateResource>(vtable[0x1C / sizeof(void*)]);
                installed += InstallHooks("creation copy", [] {
                    return AttachHook("GetPrivateResource", readPrivateResource, ReadCreationCopy);
                });
            }
            else
                ModAPI::Log("CreaturePartOpacity: creation copy hook skipped (resource manager unavailable)");
        }
        else
            ModAPI::Log("CreaturePartOpacity: dependent hook groups skipped (editor hooks unavailable)");
        ModAPI::Log("CreaturePartOpacity: SETUP COMPLETE : %u/6 hook groups installed", installed);
    }
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        // Wait for ModAPI startup so the renderer and resource manager are available
        ModAPI::AddPostInitFunction(Install);
        ModAPI::AddDisposeFunction(CloseOpacityBrush);
        ModAPI::AddDisposeFunction(ClearSeaEditorLayer);
        ModAPI::AddDisposeFunction(ClearRuntimeOpacity);
    }
    return TRUE;
}
