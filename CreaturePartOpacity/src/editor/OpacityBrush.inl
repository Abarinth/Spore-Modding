#pragma once

#include "../rendering/PreviewMeshes.inl"

namespace
{
    constexpr float opacityOffLeft = 64.0f;
    constexpr float opacityOffRight = 104.0f;
    constexpr float opacityTrackLeft = 118.0f;
    constexpr float opacityTrackRightPadding = 58.0f;
    constexpr float opacityBrushWidth = 350.0f;
    constexpr float opacityBrushMargin = 20.0f;
    constexpr float opacityBrushLeft = 260.0f;
    constexpr float opacityBrushTop = 49.0f;

    constexpr float opacityFieldOffset = 11.0f;
    constexpr int opacityFieldDigits = 3;
    constexpr float brushRayLength = 1000.0f;
    constexpr ULONGLONG brushClickLimitMs = 500; // Same half second click limit as ACP

    enum class BrushHitKind { Miss, Torso, Part };

    struct BrushHit
    {
        BrushHitKind kind = BrushHitKind::Miss;
        Editors::EditorRigblock* part = nullptr;
    };

    bool opacityBrushEnabled = false;
    int opacityBrushLevel = fullOpacity;
    Editors::cEditor* opacityBrushEditor = nullptr;
    IWindowPtr opacityBrushFrame;
    IWindowPtr opacityBrushWindow;
    ITextEditPtr opacityField;
    bool syncingOpacityField = false;
    bool normalizeOpacityFieldOnBlur = false;
    Math::Rectangle opacityBrushBounds{};
    EditorRigblockPtr opacityClickPart;
    ULONGLONG opacityClickTime = 0;

    // Old button version when using ACP, replaced with slider

    // class OpacityBrushDrawable final : public UTFWin::DefaultDrawable
    // {
    // public:
    //     OpacityBrushDrawable() { mnRefCount = 0; }

    //     void Paint(UTFWin::UIRenderer* renderer, const Math::Rectangle& area,
    //         const UTFWin::RenderParams&) override
    //     {
    //         auto& graphics = renderer->GetGraphics2D();
    //         const auto previousColor = graphics.GetColor();
    //         const float width = (area.GetWidth() - opacityLabelWidth) / opacityButtonCount;
    //         const float y = area.y1 + (area.GetHeight() - 22.0f) / 2.0f;
    //         graphics.SetColor(0xFFEDF3FC);
    //         graphics.DrawString(area.x1 + 2, y + 4, u"Opacity");
    //         constexpr const char16_t* labels[] = {u"Off", u"0%", u"10%", u"20%", u"30%", u"40%",
    //             u"50%", u"60%", u"70%", u"80%", u"90%", u"100%"};
    //         for (int i = 0; i < opacityButtonCount; ++i)
    //         {
    //             const float x = area.x1 + opacityLabelWidth + width * i;
    //             const bool selected = opacityBrushLevel == i - 1;
    //             graphics.SetColor(selected ? 0xFFB18A22 : 0xFF173949);
    //             graphics.FillRectangle(x, y, x + width - 2, y + 22);
    //             graphics.SetColor(selected ? 0xFFFFD86A : 0xFF43748B);
    //             graphics.FillBorder(x, y, x + width - 2, y + 22, 1);
    //             graphics.SetColor(0xFFFFFFFF);
    //             graphics.DrawString(x + 3, y + 4, labels[i]);
    //         }
    //         graphics.SetColor(previousColor);
    //     }
    // };

    class OpacityBrushDrawable final : public UTFWin::DefaultDrawable
    {
    public:
        OpacityBrushDrawable() { mnRefCount = 0; }

        void Paint(UTFWin::UIRenderer* renderer, const Math::Rectangle& area,
            const UTFWin::RenderParams&) override
        {
            // Paint the opacity brush UI elements
            auto& graphics = renderer->GetGraphics2D();
            const auto previousColor = graphics.GetColor();
            const float y = area.y1 + (area.GetHeight() - 22.0f) / 2.0f;

            // Use the same track endpoints as the input handler so the thumb follows the cursor
            const float left = area.x1 + opacityTrackLeft;
            const float right = area.x2 - opacityTrackRightPadding;
            const float thumb = left + (right - left) * opacityBrushLevel / fullOpacity;

            // Draw the label for the opacity brush
            graphics.SetColor(0xFFEDF3FC);
            graphics.DrawString(area.x1 + 2, y + 4, u"Opacity");
            const float offLeft = area.x1 + opacityOffLeft;
            const float offRight = area.x1 + opacityOffRight;

            // Draw the "Off" button for the opacity brush
            graphics.SetColor(opacityBrushEnabled ? 0xFF173949 : 0xFFB18A22);
            graphics.FillRectangle(offLeft, y, offRight, y + 22);
            graphics.SetColor(opacityBrushEnabled ? 0xFF43748B : 0xFFFFD86A);
            graphics.FillBorder(offLeft, y, offRight, y + 22, 1);
            graphics.SetColor(0xFFFFFFFF);
            graphics.DrawString(offLeft + 8, y + 4, u"Off");

            // Draw the slider track and thumb for the opacity brush
            graphics.SetColor(0xFF173949);
            graphics.FillRectangle(left - 6, y + 6, right + 6, y + 16);
            graphics.SetColor(opacityBrushEnabled ? 0xFFB18A22 : 0xFF43748B);
            graphics.FillRectangle(left - 6, y + 7, thumb, y + 15);
            graphics.SetColor(opacityBrushEnabled ? 0xFFFFD86A : 0xFF93AFC1);
            graphics.FillRectangle(thumb - 5, y + 2, thumb + 5, y + 20);

            // Draw the opacity field for manual input
            const float fieldLeft = right + opacityFieldOffset;
            graphics.SetColor(0xFF173949);
            graphics.FillRectangle(fieldLeft, y, area.x2 - 1, y + 22);
            graphics.SetColor(0xFF43748B);
            graphics.FillBorder(fieldLeft, y, area.x2 - 1, y + 22, 1);
            graphics.SetColor(0xFFEDF3FC);
            graphics.DrawString(area.x2 - 15, y + 4, u"%");

            // Draw the current opacity value inside the field if not being edited
            if (!opacityField)
            {
                const auto digits = std::to_string(opacityBrushLevel);
                const std::u16string number(digits.begin(), digits.end());
                graphics.DrawString(fieldLeft + 4, y + 4, number.c_str());
            }
            graphics.SetColor(previousColor);
        }
    };

    // UTFWin uses these capture slots for keyboard focus and mouse dragging respectively
    constexpr int keyboardCaptureIndex = 0;
    constexpr int mouseCaptureIndex = 1;

    std::optional<int> ParseOpacityField(std::u16string_view text)
    {
        if (text.empty() || text.size() > opacityFieldDigits)
            return std::nullopt;
        int level = 0;
        for (const auto digit : text)
        {
            if (digit < u'0' || digit > u'9')
                return std::nullopt;
            level = level * 10 + digit - u'0';
        }
        return level <= fullOpacity ? std::optional(level) : std::nullopt;
    }

    void SetOpacityBrushLevel(int level)
    {
        if (!opacityBrushEnabled || opacityBrushLevel != level)
        {
            opacityBrushEnabled = true;
            opacityBrushLevel = level;
            opacityBrushWindow->Invalidate();
        }
    }

    void SyncOpacityField()
    {
        normalizeOpacityFieldOnBlur = false;
        if (!opacityField)
            return;
        const auto digits = std::to_string(opacityBrushLevel);
        const std::u16string text(digits.begin(), digits.end());
        if (std::u16string_view(opacityField->GetText()) != text)
        {
            syncingOpacityField = true;
            opacityField->SetText(text.c_str(), 0);
            syncingOpacityField = false;
        }
    }

    void ReleaseOpacityFieldFocus()
    {
        if (opacityField)
        {
            auto* window = opacityField->ToWindow();

            // Release keyboard focus from the opacity field if it currently has it
            // Ensures that pressing Enter or clicking away will properly commit the value
            if (auto* manager = window->GetWindowManager(); manager && manager->func54h(keyboardCaptureIndex) == window)
                manager->func5Ch(keyboardCaptureIndex, window);
        }
    }

    class OpacityFieldInput final : public UTFWin::DefaultWinProc<>
    {
    public:
        int GetPriority() const override { return 100; }

        bool HandleUIMessage(UTFWin::IWindow* window, const UTFWin::Message& message) override
        {
            if (message.IsType(UTFWin::kMsgTextChanged) && !syncingOpacityField)
            {
                normalizeOpacityFieldOnBlur = true;
                if (const auto level = ParseOpacityField(opacityField->GetText()))
                    SetOpacityBrushLevel(*level);
                return false;
            }

            if (message.IsType(UTFWin::kMsgMouseDown) && message.Mouse.IsLeftButton())
            {
                if (auto* manager = window->GetWindowManager(); manager &&
                    manager->func54h(keyboardCaptureIndex) != window)
                {
                    manager->func58h(keyboardCaptureIndex, window);
                    opacityField->SetCursorAndAnchor(opacityField->GetTextLength(), 0);
                    return true;
                }
            }

            if (message.IsType(UTFWin::kMsgKeyDown) && message.Key.vkey == VK_RETURN)
            {
                if (const auto level = ParseOpacityField(opacityField->GetText()))
                    SetOpacityBrushLevel(*level);
                SyncOpacityField();
                ReleaseOpacityFieldFocus();
                return true;
            }

            if (message.IsType(UTFWin::kMsgKeyPress))
            {
                // Allow only numeric input and backspace since this is a number
                const auto digit = static_cast<char16_t>(message.KeyPress.vkey);
                if (digit == u'\b')
                    return false;
                if (digit < u'0' || digit > u'9')
                    return true;
                std::u16string text(opacityField->GetText());
                const auto [first, last] = std::minmax({opacityField->GetCursorIndex(), opacityField->GetAnchorIndex()});

                // Check the result of replacing the current selection before utfwin inserts the value
                text.replace(first, last - first, 1, digit);
                return !ParseOpacityField(text);
            }
            return false;
        }
    };

    class OpacityBrushInput final : public UTFWin::DefaultWinProc<UTFWin::kEventFlagBasicInput>
    {
    public:
        bool HandleUIMessage(UTFWin::IWindow* window, const UTFWin::Message& message) override
        {
            auto* manager = window->GetWindowManager();
            if (message.IsType(UTFWin::kMsgMouseDown) &&
                (message.Mouse.IsLeftButton() || message.Mouse.mouseButton == kMouseButtonLeft))
            {
                const float x = message.Mouse.mouseX;
                const float right = window->GetArea().GetWidth() - opacityTrackRightPadding;
                ReleaseOpacityFieldFocus();
                SyncOpacityField();
                if (x >= opacityOffLeft && x < opacityOffRight)
                {
                    opacityBrushEnabled = !opacityBrushEnabled;
                    window->Invalidate();
                }
                if (x >= opacityTrackLeft - 6 && x <= right + 6)
                {
                    if (manager && manager->func54h(mouseCaptureIndex) != window)
                        manager->func58h(mouseCaptureIndex, window);
                    SetFromMouse(window, x);
                }
                return true;
            }
            if (manager && (message.IsType(UTFWin::kMsgMouseMove) || message.IsType(UTFWin::kMsgMouseUp)) &&
                manager->func54h(mouseCaptureIndex) == window)
            {
                SetFromMouse(window, message.Mouse.mouseX);
                if (!message.Mouse.IsLeftButton())
                    manager->func5Ch(mouseCaptureIndex, window);
                return true;
            }
            return message.IsType(UTFWin::kMsgMouseUp);
        }

    private:
        static void SetFromMouse(UTFWin::IWindow* window, float x)
        {
            const float right = window->GetArea().GetWidth() - opacityTrackRightPadding;

            // Mouse capture can carry the cursor beyond either end of the track
            const float fraction = std::clamp((x - opacityTrackLeft) / (right - opacityTrackLeft), 0.0f, 1.0f);
            const int level = static_cast<int>(std::lround(fraction * fullOpacity));
            if (!opacityBrushEnabled || opacityBrushLevel != level)
            {
                SetOpacityBrushLevel(level);
                SyncOpacityField();
            }
        }
    };

    void RemoveOpacityBrushWindow()
    {
        if (!opacityBrushWindow)
            return;
        // Release capture before removing the windows it points to
        auto* window = opacityBrushWindow.get();
        ReleaseOpacityFieldFocus();
        if (opacityField)
        {
            auto* field = opacityField->ToWindow();
            if (auto* manager = field->GetWindowManager(); manager && manager->func54h(mouseCaptureIndex) == field)
                manager->func5Ch(mouseCaptureIndex, field);
        }
        if (auto* manager = window->GetWindowManager(); manager && manager->func54h(mouseCaptureIndex) == window)
            manager->func5Ch(mouseCaptureIndex, window);
        if (auto* parent = window->GetParent())
            parent->RemoveWindow(window);
        opacityField.reset();
        normalizeOpacityFieldOnBlur = false;
        opacityBrushWindow.reset();
    }

    void CloseOpacityBrush()
    {
        RemoveOpacityBrushWindow();
        opacityBrushEditor = nullptr;
        opacityBrushFrame.reset();
        opacityClickTime = 0;
        opacityClickPart.reset();
    }

    UTFWin::IWindow* GetPaintBrushFrame(Editors::cEditor& editor)
    {
        const auto* model = editor.GetEditorModel();
        if (!editor.IsActive() || !editor.IsMode(Editors::Mode::PaintMode) || !model || !editor.mpPaintPaletteUI)
            return nullptr;
        const auto& category = editor.mpPaintPaletteUI->mpActiveCategory;
        if (!category || !category->mpCategory)
            return nullptr;

        // Determine which frame to use for the brush (ACP or builder painter)
        UTFWin::IWindow* frame = nullptr;
        if (category->mpCategory->mCategoryID == id("ACP_ce_category_paintbrush") && IsCreatureEditor(model->mModelType))
            frame = category->mpPageFrame.get();
        else if (category->mpCategory->mbPaintByNumber && IsBuilder(model->mModelType))
            frame = category->mpMainFrame.get();

        // The paintbrush page can remain loaded under a hidden parent
        for (auto* window = frame; window; window = window->GetParent())
            if (!window->IsVisible())
                return nullptr;
        return frame;
    }

    bool CanApplyOpacityBrush(Editors::cEditor& editor)
    {
        // Leaving Paint can drop both frames while the brush is still enabled
        return opacityBrushEnabled && opacityBrushEditor == &editor && editedModel == editor.GetEditorModel() &&
            opacityBrushFrame && opacityBrushFrame.get() == GetPaintBrushFrame(editor);
    }

    void UpdateOpacityBrush(Editors::cEditor& editor)
    {
        // Keep the brush setting when changing modes or rebuilding the palette
        auto* frame = GetPaintBrushFrame(editor);
        if (opacityBrushFrame.get() != frame || (frame && opacityBrushEditor != &editor))
        {
            CloseOpacityBrush();
            opacityBrushFrame = frame;
            if (frame)
                opacityBrushEditor = &editor;
        }
        if (!frame)
            return;

        auto* manager = frame->GetWindowManager();
        auto* root = manager ? manager->GetMainWindow() : nullptr;
        auto* ui = editor.mpEditorUI;
        constexpr uint32_t layoutRootID = 0xFFFFFFFF;
        auto* parent = ui ? ui->mMainUI.FindWindowByID(layoutRootID) : nullptr;
        if (!root || !parent || !parent->IsVisible())
        {
            RemoveOpacityBrushWindow();
            return;
        }

        if (opacityField && normalizeOpacityFieldOnBlur)
        {
            auto* field = opacityField->ToWindow();
            if (auto* manager = field->GetWindowManager(); !manager || manager->func54h(keyboardCaptureIndex) != field)
                SyncOpacityField();
        }

        // Keep the brush above the viewport and clear of the paint palette on narrow screens
        const auto& screen = root->GetRealArea();
        const auto& parentArea = parent->GetRealArea();
        const float maxLeft = screen.GetWidth() / 2.0f - opacityBrushWidth - opacityBrushMargin;
        const float x = screen.x1 - parentArea.x1 + std::clamp(maxLeft, opacityBrushMargin, opacityBrushLeft);
        const float y = screen.y1 - parentArea.y1 + opacityBrushTop;
        const Math::Rectangle bounds{x, y, x + opacityBrushWidth, y + 28.0f};

        if (opacityBrushWindow && opacityBrushWindow->GetParent() == parent &&
            opacityBrushBounds.x1 == bounds.x1 && opacityBrushBounds.y1 == bounds.y1)
            return;

        if (!opacityBrushWindow || opacityBrushWindow->GetParent() != parent)
        {
            RemoveOpacityBrushWindow();
            opacityBrushWindow = UTFWin::IWindow::CreatePanel(parent);
            opacityBrushWindow->SetFlag(UTFWin::kWinFlagAlwaysInFront, true);
            opacityBrushWindow->SetDrawable(new OpacityBrushDrawable());
            opacityBrushWindow->AddWinProc(new OpacityBrushInput());
            opacityField = UTFWin::ITextEdit::Create();
            if (opacityField)
            {
                opacityField->SetWrapMode(UTFWin::TextEditWarpMode::SingleLine);
                opacityField->SetMaxTextLength(opacityFieldDigits);
                opacityField->SetTextEditFlag(UTFWin::ITextEdit::kFlagAcceptReturn, false);
                opacityField->SetTextEditFlag(UTFWin::ITextEdit::kFlagEnableClipboard, false);
                opacityField->SetTextEditFlag(UTFWin::ITextEdit::kFlagHideInactiveSelection, true);
                opacityField->SetBorderWidth(Math::Rectangle(4, 2, 14, 2));
                opacityField->SetColor(UTFWin::TextColors::Background, 0x00000000);
                opacityField->SetColor(UTFWin::TextColors::Text, 0xFFEDF3FC);
                auto* field = opacityField->ToWindow();
                field->SetFlag(UTFWin::kWinFlagEnabled, true);
                field->SetFlag(UTFWin::kWinFlagVisible, true);
                opacityBrushWindow->AddWindow(field);
                field->AddWinProc(new OpacityFieldInput());
                SyncOpacityField();
            }
        }
        opacityBrushBounds = bounds;
        opacityBrushWindow->SetLayoutArea(bounds);
        if (opacityField)
        {
            const float width = bounds.GetWidth();
            opacityField->ToWindow()->SetLayoutArea(
                Math::Rectangle(width - opacityTrackRightPadding + opacityFieldOffset, 3, width - 1, 25));
        }
    }

    // Read the active bone transforms from the skinning section of the render model
    const RenderWare::SkinMatrixBuffer* GetSkinMatrices(const Graphics::cModelInstance& instance)
    {
        const auto* file = instance.mpRenderWare.get();
        const auto* header = file ? file->mpHeader : nullptr;
        if (!header || !header->mpSectionInfos)
            return nullptr;
        for (size_t i = 0; i < header->mnSectionCount; ++i)
        {
            const auto& section = header->mpSectionInfos[i];
            if (section.typeCode == RenderWare::SkinsInK::RW_TYPE && section.mpData)
                return static_cast<const RenderWare::SkinsInK*>(section.mpData)->mpSkinMatrixBuffer;
        }
        return nullptr;
    }

    // Keep CPU copies of the bind pose vertices and indices so clicks can reuse them
    void ReadPaintPickMeshes(const Graphics::cModelInstance& instance)
    {
        if (paintSkinRegions.pickInstance == &instance && !paintSkinRegions.pickMeshes.empty())
            return;
        paintSkinRegions.pickInstance = &instance;
        auto& meshes = paintSkinRegions.pickMeshes;
        meshes.clear();
        for (size_t i = 0; i < instance.mMeshes.size(); ++i)
        {
            const auto* mesh = instance.mMeshes[i];
            if (!mesh || mesh->primitiveType != D3DPT_TRIANGLELIST || !mesh->pIndexBuffer ||
                !mesh->pIndexBuffer->pDXBuffer)
                continue;
            SkinGeometry::Mesh pick;
            if (!ReadSkinVertices(*mesh, pick))
                continue;
            pick.indexBuffer = mesh->pIndexBuffer->pDXBuffer;
            pick.range.firstIndex = static_cast<UINT>(mesh->pIndexBuffer->startIndex + mesh->firstIndex);
            pick.range.triangleCount = static_cast<UINT>(mesh->triangleCount);

            // Each mesh has a pair containing the first joint and the number of joints
            const size_t range = 2 * i;
            if (range + 1 < instance.mBoneRanges.size() && instance.mBoneRanges[range] >= 0)
                pick.boneOffset = instance.mBoneRanges[range];
            if (SkinGeometry::ReadIndices(pick))
            {
                pick.vertexBuffer.Reset();
                pick.indexBuffer.Reset();
                meshes.push_back(std::move(pick));
            }
        }
    }

    // Brush behaviour and compatability with ACP
    // Use similar raycasting so the opacity targets the same part as ACP brush
    // Also needs to support soft limbs and torso/body
    // https://github.com/emd4600/advanced-creature-paint/blob/main/AdvancedCreaturePaint/UserInteractionDetours.cpp

    // Test the skin triangles when the editor cannot pick a soft limb directly
    std::optional<float> IntersectPaintTriangle(const Math::Vector3& origin, const Math::Vector3& direction,
        const Math::Vector3& a, const Math::Vector3& b, const Math::Vector3& c)
    {
        // Skip triangles whose plane is nearly parallel to the ray
        const auto edge1 = b - a;
        const auto edge2 = c - a;
        const auto p = direction.Cross(edge2);
        const float determinant = edge1.Dot(p);
        if (std::abs(determinant) < 1e-6f)
            return std::nullopt;

        // Solve for u and v along the triangle edges and the distance along the ray
        const auto offset = origin - a;
        const float u = offset.Dot(p) / determinant;
        const auto q = offset.Cross(edge1);
        const float v = direction.Dot(q) / determinant;
        const float distance = edge2.Dot(q) / determinant;

        // Keep hits inside the triangle and in front of the ray origin
        if (u >= 0 && v >= 0 && u + v <= 1 && distance >= 0)
            return distance;
        return std::nullopt;
    }

    BrushHit FindPaintSkinTarget(Anim::AnimatedCreature& actor,
        const Math::Vector3& origin, const Math::Vector3& direction)
    {
        const auto& classification = GetPaintSkinRegions(actor);
        const auto* model = static_cast<const Graphics::cMWModelInternal*>(actor.GetModel());
        const int lod = model->mLodIndex;
        const auto* instance = lod >= 0 && lod < 4 ? model->mMeshLods[lod].get() : model->mMeshLodHi.get();
        if (!instance)
            instance = model->mMeshLods[0].get();
        const auto* matrices = instance ? GetSkinMatrices(*instance) : nullptr;

        // A skin hit needs the same pose that the renderer is drawing
        // Skip picking when the current mesh has no bone transforms
        if (!matrices || !matrices->mpData || !matrices->mnCount)
            return {};

        ReadPaintPickMeshes(*instance);
        const auto transform = actor.GetModel()->GetTransform();
        float nearest = brushRayLength;
        BrushHit result;
        std::vector<Math::Vector3> posed;

        // Skip triangle picking when there are no regions to map back to a part or the torso
        if (classification.parts.empty())
            return {};

        SkinGeometry::TriangleInfluence influence(classification.limbGroups);

        // Each draw mesh has its own vertices and each vertex can follow several bones
        // Mesh > verticies > bones
        for (const auto& mesh : paintSkinRegions.pickMeshes)
        {
            // Pose the cached vertices using the current bone transforms and weights
            posed.resize(mesh.bones.size());
            for (size_t i = 0; i < mesh.bones.size(); ++i)
            {
                const auto& vertex = mesh.bones[i];
                const auto& p = vertex.position;
                Math::Vector3 position{};
                unsigned weight = 0;
                for (size_t j = 0; j < vertex.indices.size(); ++j)
                {
                    const auto slot = mesh.boneOffset + SkinGeometry::JointSlot(vertex.indices[j]);
                    if (!vertex.weights[j] || slot >= matrices->mnCount)
                        continue; // Skip if the weight is zero or the bone slot is out of range

                    // Apply the bone transform to the original vertex before blending its contribution
                    const auto& m = matrices->mpData[slot].m;
                    const Math::Vector3 moved{
                        m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
                        m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
                        m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
                    position += moved * static_cast<float>(vertex.weights[j]);
                    weight += vertex.weights[j];
                }

                // Put the posed vertex in world space to match the ray
                posed[i] = transform.GetRotation() * ((weight ? position / static_cast<float>(weight) : p) *
                    transform.GetScale()) + transform.GetOffset();
            }

            // Keep the closest triangle along the ray
            for (size_t i = 0; i < mesh.indices.size(); i += 3)
            {
                const auto a = mesh.indices[i] - mesh.range.minVertex;
                const auto b = mesh.indices[i + 1] - mesh.range.minVertex;
                const auto c = mesh.indices[i + 2] - mesh.range.minVertex;
                const auto distance = IntersectPaintTriangle(origin, direction, posed[a], posed[b], posed[c]);
                if (!distance || *distance >= nearest)
                    continue;
                nearest = *distance;

                // Use the triangle's bone weights to identify the limb or torso
                for (const auto corner : {a, b, c})
                    influence.AddVertex(mesh.bones[corner], classification.regions, mesh.boneOffset);
                auto* part = classification.parts[influence.TakeDominantRegion()];
                result = part ? BrushHit{BrushHitKind::Part, part} : BrushHit{BrushHitKind::Torso};
            }
        }
        return result;
    }

    // Match the native paint picker's result layout so it can write into our buffer
    struct EditorPartHit
    {
        Editors::EditorRigblock* part;
        Graphics::Model* model;
        Math::Vector3 position;
        bool skin;
        int handleIndex;
    };
    static_assert(offsetof(EditorPartHit, skin) == 0x14 && sizeof(EditorPartHit) == 0x1C);

    BrushHit FindOpacityBrushTarget(Editors::cEditor& editor, float x, float y)
    {
        auto* world = editor.mpMainModelWorld.get();
        auto* viewer = GameModeManager.GetViewer();
        Math::Vector3 origin, direction;
        if (!world || !viewer || !viewer->GetCameraToPoint(x, y, origin, direction))
            return {};

        // Extend the cursor ray into the scene for Spore's model picker
        const auto end = origin + brushRayLength * direction;

        // Use the same rigblock raycast as IntersectPaintableRigblockModel in ACP for compatibility
        // https://github.com/emd4600/advanced-creature-paint/blob/main/AdvancedCreaturePaint/UserInteractionDetours.cpp#L60-L71
        Graphics::FilterSettings parts;
        parts.SetRequiredGroup(static_cast<uint32_t>(Graphics::ModelGroups::Rigblock));
        parts.SetExcludedGroup(static_cast<uint32_t>(Graphics::ModelGroups::Vertebra));
        Editors::EditorRigblock* proceduralHit = nullptr;
        if (auto* hit = world->FindFirstModelAlongLine(origin, end, nullptr, nullptr, nullptr, parts))
        {
            auto* owner = hit->GetOwner();
            auto* part = owner ? object_cast<Editors::EditorRigblock>(owner) : nullptr;
            if (part && !IsVertebra(part) && part->mpEditorModel == editedModel)
            {
                if (!IsProceduralLimb(part))
                    return {BrushHitKind::Part, part};
                proceduralHit = part;
            }
        }

        // Use Spore's Paint picker for limbs and vertebrae
        using PickEditorPart = EditorPartHit*(__thiscall*)(Editors::cEditor*, EditorPartHit*, float, float, bool);
        const auto pickEditorPart = reinterpret_cast<PickEditorPart>(editorTargets.pickEditorPart);
        EditorPartHit highlight{};
        pickEditorPart(&editor, &highlight, x, y, true);
        if (highlight.part && highlight.part->mpEditorModel == editedModel)
        {
            if (IsProceduralLimb(highlight.part))
                return {BrushHitKind::Part, highlight.part};
            if (IsVertebra(highlight.part))
                return {BrushHitKind::Torso};
        }
        if (proceduralHit)
            return {BrushHitKind::Part, proceduralHit};

        // Soft limbs need a triangle hit on the skin mesh
        auto* actor = GetEditorActor(editor);
        if (actor && actor->p_cid && actor->GetModel() &&
            std::any_of(editedModel->mRigblocks.begin(), editedModel->mRigblocks.end(),
                [](const auto& part) { return IsProceduralLimb(part.get()); }))
        {
            const auto target = FindPaintSkinTarget(*actor, origin, direction);
            if (target.kind != BrushHitKind::Miss)
                return target;
            if (highlight.skin)
                return {BrushHitKind::Torso};
            return {};
        }

        // A skin or actor hit here is enough to identify the torso
        if (highlight.skin)
            return {BrushHitKind::Torso};
        Graphics::FilterSettings body;
        body.SetRequiredGroup(static_cast<uint32_t>(Graphics::ModelGroups::AnimatedCreature));
        if (actor && actor->GetModel() &&
            world->FindFirstModelAlongLine(origin, end, nullptr, nullptr, nullptr, body) == actor->GetModel())
            return {BrushHitKind::Torso};
        return {};
    }

    member_detour(OpacityBrushMouseDown, Editors::cEditor, bool(MouseButton, float, float, MouseState))
    {
        bool detoured(MouseButton button, float x, float y, MouseState state)
        {
            if (button == kMouseButtonLeft)
            {
                if (normalizeOpacityFieldOnBlur)
                    SyncOpacityField();
                ReleaseOpacityFieldFocus();

                opacityClickTime = 0;
                opacityClickPart.reset();
                if (CanApplyOpacityBrush(*this))
                {
                    auto* model = GetEditorModel();
                    if (IsBuilder(model->mModelType))
                    {
                        // Use the native click paint target and leave the paint sampler alone
                        constexpr int paintByNumber = 0x01;
                        constexpr int samplePaint = 0x10;
                        auto* part = mpActivePart.get();
                        if (!opacityBrushWindow || field_397 || !(field_3C & paintByNumber) || (field_3C & samplePaint) ||
                            !part || part->mpEditorModel != model || !SetEditorOpacity(*model, part, opacityBrushLevel))
                            return original_function(this, button, x, y, state);

                        // Spore commits on mouse down when paint is selected
                        // Opacity alone needs its own entry
                        const int historyIndex = mEditHistoryIndex;
                        const bool handled = original_function(this, button, x, y, state);
                        if (GetEditorModel() == model && mEditHistoryIndex == historyIndex)
                            CommitEditHistory(true);
                        return handled;
                    }

                    const auto target = FindOpacityBrushTarget(*this, x, y);
                    if (target.kind != BrushHitKind::Miss)
                    {
                        // Hold the part until the button is released and use the timestamp alone for a torso hit
                        // Match how ACP records part clicks
                        opacityClickPart = target.part;
                        opacityClickTime = GetTickCount64();
                    }
                }
            }
            return original_function(this, button, x, y, state);
        }
    };

    member_detour(OpacityBrushMouseUp, Editors::cEditor, bool(MouseButton, float, float, MouseState))
    {
        bool detoured(MouseButton button, float x, float y, MouseState state)
        {
            if (button != kMouseButtonLeft || !opacityClickTime)
                return original_function(this, button, x, y, state);

            const auto time = std::exchange(opacityClickTime, 0);
            const auto part = std::exchange(opacityClickPart, {});
            bool commitOpacity = false;

            // Treat it as a click only if it was quick and ended on the same target
            if (GetTickCount64() - time < brushClickLimitMs && CanApplyOpacityBrush(*this))
            {
                const auto target = FindOpacityBrushTarget(*this, x, y);
                if (target.kind != BrushHitKind::Miss && target.part == part.get())
                {
                    // Apply first so the colour brush records both edits
                    const bool changed = SetEditorOpacity(*editedModel, part.get(), opacityBrushLevel);

                    // ACP doesn't add a paint history entry for the torso or a procedural limb
                    commitOpacity = changed && (!part || IsProceduralLimb(part.get()));
                }
            }

            const bool handled = original_function(this, button, x, y, state);
            if (commitOpacity)
                CommitEditHistory(true);
            return handled;
        }
    };
}
