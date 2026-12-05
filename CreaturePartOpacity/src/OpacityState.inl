#pragma once

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <Spore/App/IPropManager.h>
#include <Spore/BasicIncludes.h>
#include <Spore/CommonIDs.h>
#include <Spore/Editors/Editor.h>
#include <Spore/Editors/cEditorSkinMesh.h>
#include <Spore/Graphics/IModelManager.h>
#include <Spore/Graphics/IRenderer.h>
#include <Spore/Graphics/RenderUtils.h>
#include <Spore/Palettes/PaletteCategoryUI.h>
#include <Spore/Palettes/PaletteUI.h>
#include <Spore/Resource/IResourceManager.h>
#include <Spore/RenderWare/Mesh.h>
#include <Spore/RenderWare/VertexDescription.h>
#include <Spore/RenderWare/SkinsInK.h>
#include <Spore/UTFWin/ITextEdit.h>
#include <Spore/UTFWin/IWindowManager.h>
#include <wrl/client.h>

#include "NativeHooks.h"
#include "persistence/OpacityFooter.h"
#include "rendering/OpacityShader.h"
#include "rendering/PreviewMeshGeometry.h"
#include "rendering/SkinGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <intrin.h>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
    using SkinGeometry::fullOpacity;
    // The shortcut steps by 10% and the brush accepts any whole percent
    constexpr int opacityKeyStep = 10;
    constexpr uint32_t creaturePartsGroup = 0x40626000;

    using PartDraw = void(__thiscall*)(Graphics::cModelInstance*, RenderWare::Mesh*, int, void*, void*);
    using ModelDraw = int(__thiscall*)(Graphics::cModelInstance*, void*, void*);
    struct ModelDrawEntry
    {
        Graphics::cMWModelInternal* model;
        float sortKey;
    };

    // Last points past the entries Spore draws and capacity marks the end of the buffer
    struct ModelDrawList
    {
        ModelDrawEntry* first;
        ModelDrawEntry* last;
        ModelDrawEntry* capacity;
    };

    // Setup for model list and world draw hooks
    using ModelListDraw = void(__thiscall*)(void*, int, ModelDrawList*, int, void*, App::cViewer*);
    using ModelWorldDraw = void(__thiscall*)(Graphics::ILayer*, int, int, App::cViewer**,
        Graphics::RenderStatistics&);
    using MeshRender = void(__thiscall*)(RenderWare::Mesh*);
    using PreviewLoad = Anim::AnimatedCreature*(__thiscall*)(void*, const ResourceKey&, int, int);
    using BuilderPreviewLoad = Graphics::Model*(__thiscall*)(void*, uint32_t, uint32_t);
    using PreviewUnload = void(__thiscall*)(void*);
    using PreviewSceneDraw = void(__thiscall*)(void*, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    using RuntimeModelCreate = Graphics::Model*(__thiscall*)(Graphics::IModelWorld*, uint32_t, uint32_t, int);
    using RuntimeModelDelete = void(__thiscall*)(Graphics::IModelWorld*, Graphics::Model*, bool);
    using RuntimeCreatureLoad = Anim::AnimatedCreature*(__thiscall*)(void*, const ResourceKey&, int,
        const Math::Vector3&, const Math::Quaternion&, bool);
    using RuntimeBakedCreatureLoad = Anim::AnimatedCreature*(__thiscall*)(void*,
        Editors::cCreatureDataResource* const*, int, const Math::Vector3&, const Math::Quaternion&, bool);
    using DeviceDraw = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    using DrawPrimitive = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
    using DrawPrimitiveUp = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
    using DrawIndexedUp = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT,
        const void*, D3DFORMAT, const void*, UINT);
    struct PartOpacity
    {
        EditorRigblockPtr part;
        int level;
    };

    struct LoadedOpacity
    {
        // Use the first part to check the pending load on the next editor update
        Editors::EditorModel* model;
        const Editors::EditorRigblock* firstPart;
        std::vector<uint8_t> levels;
    };

    // Continued setup
    std::vector<PartOpacity> editedParts;
    std::vector<PartOpacity> mirroredCloneLevels;
    Editors::EditorModel* editedModel = nullptr;
    std::optional<LoadedOpacity> loadedOpacity;
    bool captainOpacityLoaded = false;

    // Keep the values with the resource until Spore frees it
    std::mutex resourceOpacityMutex;
    std::unordered_map<const Resource::ResourceObject*, std::vector<uint8_t>> resourceOpacity;
    NativeHooks::EditorTargets editorTargets{};
    PartDraw drawPart = nullptr;
    ModelDraw drawModel = nullptr;
    ModelListDraw drawModelList = nullptr;
    ModelWorldDraw drawModelWorld = nullptr;
    MeshRender renderMesh = nullptr;
    PreviewLoad loadPreview = nullptr;
    BuilderPreviewLoad loadBuilderPreview = nullptr;
    PreviewUnload unloadPreview = nullptr;
    PreviewSceneDraw drawPreviewScene = nullptr;
    RuntimeModelCreate createRuntimeModel = nullptr;
    RuntimeModelDelete deleteRuntimeModel = nullptr;
    RuntimeCreatureLoad loadRuntimeCreature = nullptr;
    RuntimeBakedCreatureLoad loadRuntimeBakedCreature = nullptr;
    DeviceDraw drawIndexed = nullptr;
    DrawPrimitive drawPrimitive = nullptr;
    DrawPrimitiveUp drawPrimitiveUp = nullptr;
    DrawIndexedUp drawIndexedUp = nullptr;

    // Current part and skin for the mesh hooks
    thread_local int currentOpacity = fullOpacity;
    thread_local const Editors::cEditorSkinMesh* currentSkin = nullptr;
    thread_local size_t nextSkinTriangle = 0;
    thread_local bool drawingFadedModels = false;
    
    // The depth pass selects the nearest surface for the later blended color pass
    enum class SurfacePass { None, Depth, Color };
    thread_local SurfacePass surfacePass = SurfacePass::None;
    thread_local bool surfaceDepthFailed = false;
    DWORD colorTargetCount = 1;
    bool reportedShaderFailure = false;
    int torsoOpacity = fullOpacity;
    std::vector<SkinGeometry::Mesh> skinMeshes;

    using AttachmentOpacities = std::unordered_map<const Graphics::Model*, int>;

    struct PreviewOpacity
    {
        struct BakedDetail
        {
            Math::BoundingBox bounds;
            Math::Matrix3 orientation;
            Math::Vector3 position;
            float scale;
            size_t region;
            UINT sourceTriangles;
            size_t blockID;
            bool inheritsFadedJoint;
        };

        struct AttachmentSkin
        {
            uint32_t instanceID;
            uint32_t groupID;
            int submesh;
            size_t region;
        };

        Graphics::IModelWorld* world;
        const Graphics::Model* skin;
        const Anim::anim_cid* animation;
        
        // Opacity is indexed by region and regions map skeleton joints back to parts
        std::vector<uint8_t> levels;
        std::vector<size_t> regions;
        std::vector<size_t> limbGroups;
        AttachmentOpacities attachments;
        std::vector<int> editorAttachmentLevels;
        std::vector<SkinGeometry::Mesh> meshes;
        std::vector<AttachmentSkin> attachmentSkin;
        std::vector<BakedDetail> bakedDetails;
        
        // The bake can drop rigid detail joints from the end of the rigblock table
        size_t mergedJointCount = 0;
        size_t opaqueRegion = 0;
        std::map<std::pair<uintptr_t, size_t>, std::vector<size_t>> extendedRegions;
        ResourceKey creationKey{};
    };

    // Several preview actors can be on screen at once
    std::unordered_map<void*, PreviewOpacity> previewOpacities;

    struct BuilderPreviewOpacity
    {
        struct Part
        {
            UINT count;
            uint8_t level;
            int mirror;
            float x;
            std::vector<UINT> sourceMeshes;
        };

        struct Span
        {
            UINT first;
            UINT count;
            size_t part;
            uint8_t level;
        };

        struct Mesh
        {
            const RenderWare::Mesh* mesh;
            std::vector<Span> spans;
            // Unset until the first draw, false if the mesh should use Spore's normal draw
            std::optional<bool> resolved;
        };

        void* owner;
        Graphics::IModelWorld* world;
        Graphics::Model* model;
        ModelPtr retainedPreviewModel;
        ResourceKey geometryKey;
        bool sea;
        std::vector<Part> parts;
        std::map<const Graphics::cModelInstance*, std::vector<Mesh>> layouts;
    };

    std::optional<BuilderPreviewOpacity> builderPreviewOpacity;
    thread_local BuilderPreviewOpacity* builderPreviewDraw = nullptr;
    thread_local BuilderPreviewOpacity::Mesh* builderPreviewMesh = nullptr;

    struct RuntimeOpacity
    {
        std::optional<PreviewOpacity> creature;
        std::optional<BuilderPreviewOpacity> builder;
    };

    // One creature binding is shared by its skin and separately drawn attachments
    struct RuntimeBinding
    {
        std::shared_ptr<RuntimeOpacity> opacity;
        bool attachment = false;
    };

    std::mutex runtimeOpacityMutex;
    std::unordered_map<const Graphics::Model*, RuntimeBinding> runtimeOpacity;
    thread_local bool loadingPreview = false;

    // Visual glitch in sea editor is making transparency render badly
    // Retain the native draw context so faded hulls can draw after the water
    struct SeaPreviewDraw
    {
        Graphics::ILayer* layer = nullptr;
        int layerIndex = 0;
        std::array<App::cViewer*, 4> viewers{};
        Graphics::Model* model = nullptr;
        std::optional<ModelDrawEntry> creation;
        int alphaList = 0;
        bool hasFadedParts = false;
        bool capturing = false;
        bool replaying = false;
    };

    thread_local SeaPreviewDraw* seaPreviewDraw = nullptr;

    struct EditorAnimationOpacity
    {
        const Graphics::Model* model = nullptr;
        const Anim::anim_cid* animation = nullptr;
        const Editors::cCreatureDataResource* baked = nullptr;
        std::optional<PreviewOpacity> opacity;
    };

    EditorAnimationOpacity editorAnimationOpacity;

    struct TestDriveActor
    {
        const Anim::anim_cid* animation = nullptr;
        const Graphics::Model* model = nullptr;

        bool Matches(Anim::AnimatedCreature* actor) const
        {
            return animation && model && actor && actor->p_cid == animation && actor->GetModel() == model;
        }
    };

    TestDriveActor testDriveActor;
    thread_local PreviewOpacity* previewDraw = nullptr;
    thread_local bool drawingPreviewSkin = false;
    thread_local const std::vector<size_t>* previewSkinRegions = nullptr;
    thread_local size_t previewBoneOffset = 0;

    struct WorldDrawScope
    {
        // Keep anything deferred from the opaque list until the alpha list draws
        void* world;
        bool drawHandlesLast;
        std::vector<ModelDrawEntry> deferredAttachments;
        std::optional<AttachmentOpacities> attachments;
        std::optional<ModelDrawEntry> deferredBuilder;
        bool deferSeaParts = false;
        bool deferOutfitterSkin = false;
        std::vector<ModelDrawEntry> deferredSkin;
    };

    struct SeaEditorDraw
    {
        Graphics::ILayer* layer = nullptr;
        const Editors::EditorModel* model = nullptr;
        bool replaying = false;
        std::array<std::vector<ModelDrawEntry>, 2> parts;
        AttachmentOpacities levels;
    };

    // Spore's editor layer 13 contains the creation and pedestal, including their shadows
    constexpr int seaEditorCreationLayer = 13;
    ILayerPtr seaEditorLayer;
    int seaEditorLayerIndex = -1;
    thread_local SeaEditorDraw seaEditorDraw;
    thread_local WorldDrawScope* worldDrawScope = nullptr;
    thread_local bool drawingOpacityShadow = false;
    thread_local bool drawingIdentifiedModels = false;

    struct MaskRegion
    {
        Math::Rectangle bounds;
        int level;
    };

    using PixelShader = Microsoft::WRL::ComPtr<IDirect3DPixelShader9>;
    using VertexShader = Microsoft::WRL::ComPtr<IDirect3DVertexShader9>;
    struct MaskShaders
    {
        PixelShader original;
        VertexShader originalVertex;
        VertexShader relay;
        PixelShader outside;
        PixelShader inside;
        UINT outsideStart = 0;
        UINT insideStart = 0;
        size_t regionCount = 0;
    };
    std::vector<MaskShaders> maskShaders;
}
