#include "ShareBadge.h"

#include <Spore/BasicIncludes.h>
#include <Spore/Editors/Editor.h>
#include <Spore/Editors/EditorUI.h>
#include <Spore/UTFWin/IWindowManager.h>
#include <Spore/UTFWin/UIRenderer.h>

#include <algorithm>
#include <cmath>

// TODO : maybe make the badge clickable so it can do something to help identify problematic parts?
// Automatically select the last part which is currently triggering a share risk for instance, if applicable?

namespace CreatureShareSafety
{
    namespace
    {
        IWindowPtr badge;
        Finding displayed = Finding::Unknown;
        ULONGLONG nextCheck = 0;

        const char16_t* Label(Finding finding)
        {
            switch (finding)
            {
            case Finding::Clear:         return u"Share check: passed";
            case Finding::Unknown:       return u"Share check: incomplete";
            case Finding::MissingPart:   return u"Share risk: missing part";
            case Finding::CustomPart:    return u"Share risk: custom part";
            case Finding::WrongEditorPart: return u"Share risk: wrong editor part";
            case Finding::HiddenCellPart: return u"Share risk: hidden cell part";
            case Finding::Scale:         return u"Share risk: part scale";
            case Finding::CustomPaint:   return u"Share risk: custom paint";
            case Finding::CustomTexture: return u"Share risk: custom texture";
            case Finding::Complexity:    return u"Share risk: part complexity";
            case Finding::Bones:         return u"Share risk: bone complexity";
            case Finding::BakedParts:    return u"Share risk: baked part limit";
            case Finding::TotalParts:    return u"Share risk: total part limit";
            case Finding::Geometry:      return u"Share risk: geometry limit";
            case Finding::Mouth:         return u"Share risk: add a mouth";
            case Finding::Name:          return u"Share risk: add a name";
            }
            return u"Share check: incomplete";
        }

        // Rounded rectangle with a rectangle look to match spore's style
        void FillCapsule(UTFWin::Graphics2D& graphics, const Math::Rectangle& area, Math::Color top, Math::Color bottom)
        {
            const float radius = area.GetHeight() * 0.5f;
            const auto colorAt = [&](float height)
            {
                const auto blend = [height](uint8_t first, uint8_t last)
                {
                    return static_cast<uint8_t>(std::lround(first + (last - first) * height));
                };
                return Math::Color(blend(top.r, bottom.r), blend(top.g, bottom.g), blend(top.b, bottom.b),
                    blend(top.a, bottom.a));
            };

            // Join horizontal strips along both semicircular ends and shade vertically
            // Each strip has a flat color across each horizontal edge and blends between the edges
            // Might be a better way of smoothing this?
            constexpr int strips = 12;
            float y = area.y1;
            float inset = radius;
            auto color = top;
            for (int i = 1; i <= strips; ++i)
            {
                const float height = static_cast<float>(i) / strips;
                const float nextY = area.y1 + area.GetHeight() * height;
                
                // Normalize the strip height around the center and use the circle equation to find the end inset
                const float fromCenter = 2 * height - 1;
                const float nextInset = radius * (1 - std::sqrt(1 - fromCenter * fromCenter));
                const auto nextColor = colorAt(height);
                graphics.FillQuadGradient({area.x2 - inset, y}, color, {area.x1 + inset, y}, color,
                    {area.x1 + nextInset, nextY}, nextColor, {area.x2 - nextInset, nextY}, nextColor);
                y = nextY;
                inset = nextInset;
                color = nextColor;
            }
        }

        class BadgeDrawable final : public UTFWin::DefaultDrawable
        {
        public:
            BadgeDrawable() { mnRefCount = 0; }

            void Paint(UTFWin::UIRenderer* renderer, const Math::Rectangle& area,
                const UTFWin::RenderParams&) override
            {
                auto& graphics = renderer->GetGraphics2D();
                const auto previousColor = graphics.GetColor();
                graphics.SetColor(0xFFFFFFFF); // white
                FillCapsule(graphics, area, 0xFF8499A9, 0xFF344758); // outer capsule gradient
                FillCapsule(graphics, {area.x1 + 1, area.y1 + 1, area.x2 - 1, area.y2 - 1}, 0xFF365365, 0xFF112231); // inner capsule gradient
                const uint32_t color = displayed == Finding::Clear ? 0xFF80E6A1 :
                    displayed == Finding::Unknown ? 0xFFFFD37C : 0xFFFF9494; // color for the badge based on the status
                const float middle = (area.y1 + area.y2) * 0.5f;
                FillCapsule(graphics, {area.x1 + 10, middle - 3.5f, area.x1 + 17, middle + 3.5f}, color, color);
                graphics.SetColor(color);
                graphics.DrawString(area.x1 + 23, middle - 7, Label(displayed));
                graphics.SetColor(previousColor);
            }
        };
    }

    void CloseBadge()
    {
        if (badge)
        {
            if (auto* parent = badge->GetParent())
                parent->RemoveWindow(badge.get());
            badge.reset();
        }
        nextCheck = 0;
    }

    void UpdateBadge()
    {
        auto* editor = Editors::GetEditor();
        auto* model = editor && editor->IsActive() ? editor->GetEditorModel() : nullptr;
        if (!model || !(editor->IsMode(Editors::Mode::BuildMode) || editor->IsMode(Editors::Mode::PaintMode) ||
            editor->IsMode(Editors::Mode::PlayMode)))
        {
            CloseBadge();
            return;
        }
        if (!HasEditorProfile(model->mModelType))
        {
            CloseBadge();
            return;
        }
        auto* manager = UTFWin::IWindowManager::Get();
        auto* root = manager ? manager->GetMainWindow() : nullptr;

        // Let the current editor layout control visibility and layering
        constexpr uint32_t layoutRootID = 0xFFFFFFFF;
        UTFWin::IWindow* parent = nullptr;
        if (editor->IsMode(Editors::Mode::PlayMode))
        {
            if (editor->mpPlayMode && editor->mpPlayMode->mpUI)
            {
                // Test Drive controls are loaded inside a narrower panel
                // Use the full width native frame that contains the panel
                constexpr uint32_t testDriveFrameID = 0x065E4EF4;
                auto* controls = editor->mpPlayMode->mpUI->mMainLayout.FindWindowByID(layoutRootID);
                for (auto* window = controls; window; window = window->GetParent())
                    if (window->GetControlID() == testDriveFrameID)
                    {
                        parent = window;
                        break;
                    }
            }
        }
        else if (auto* ui = editor->mpEditorUI)
        {
            parent = ui->mSharedUI.FindWindowByID(layoutRootID);
            if (!parent)
                parent = ui->mMainUI.FindWindowByID(layoutRootID);
        }

        // Make sure the badge doesn't stay visible if the root or parent is not available or not visible
        if (!root || !parent || !parent->IsVisible())
        {
            CloseBadge();
            return;
        }

        // Switching editor modes can replace the whole layout under the badge
        if (!badge || badge->GetParent() != parent)
        {
            CloseBadge();
            badge = UTFWin::IWindow::CreatePanel(parent);
            badge->SetFlag(UTFWin::kWinFlagAlwaysInFront, true);
            badge->SetIgnoreMouse(true);
            badge->SetDrawable(new BadgeDrawable());
        }

        // Layout units sized for one line of badge text beside the editor's existing controls
        constexpr float badgeWidth = 213.0f;
        constexpr float badgeHeight = 24.0f;
        const auto& rootArea = root->GetRealArea();
        const auto& parentArea = parent->GetRealArea();

        // Convert the screen edge to parent coordinates and leave room for the save controls on smaller screens
        const float right = rootArea.x2 - parentArea.x1 - 193.0f;
        const float bottom = rootArea.y2 - parentArea.y1 - 3.0f;
        const Math::Rectangle bounds{right - badgeWidth, bottom - badgeHeight, right, bottom};
        const auto& current = badge->GetArea();
        if (current.x1 != bounds.x1 || current.y1 != bounds.y1)
            badge->SetLayoutArea(bounds);

        const auto now = GetTickCount64();
        if (now < nextCheck)
            return;

        // The badge can move with the UI every frame while the creation check runs five times a second
        nextCheck = now + 200;
        const auto finding = EvaluateCreation(*editor, *model);
        if (finding != displayed)
        {
            displayed = finding;
            badge->Invalidate();
        }
    }
}
