#include "ui/WorldImageControl.h"

#include "base/Geometry.h"
#include "engine/ScriptArguments.h"
#include "game/ScriptMap.h"
#include "graphics/VXImage.h"
#include "ui/Control.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/World.h"

namespace
{
const unsigned int CONTROL_FLAGS = 3;
const int FRAME_MARGIN = 5;

// Vertical foreshortening of the map projection, in 1/256ths.
const int VERTICAL_SCALE = 181;

CWindow* GetZoomMapWindow()
{
    return g_zoomMapView;
}

Point32 ProjectToScreen(int worldX, int worldY)
{
    Point32 position(worldX, worldY);
    int elevation = g_world->SampleHeight(&position);
    position.y = (worldY * VERTICAL_SCALE >> 8) - elevation;

    Point32 projected;
    g_zoomMapView->ScalePointToZoomMap(&projected, &position);
    projected.x += g_zoomMapView->screenOrigin.x;
    projected.y += g_zoomMapView->screenOrigin.y;
    return projected;
}

Rect16 GetExpandedFrame(CVXImage* image)
{
    Rect32 buffer;
    const Rect32* frame = image->GetFrameBounds(&buffer);
    Rect16 expanded;
    expanded.left = static_cast<short>(frame->left - FRAME_MARGIN);
    expanded.top = static_cast<short>(frame->top - FRAME_MARGIN);
    expanded.right = static_cast<short>(frame->right + FRAME_MARGIN);
    expanded.bottom = static_cast<short>(frame->bottom + FRAME_MARGIN);
    return expanded;
}

Point32 GetFrameCenter(CVXImage* image)
{
    Rect32 buffer;
    const Rect32* frame = image->GetFrameBounds(&buffer);
    return Point32((frame->left + frame->right) / 2, (frame->top + frame->bottom) / 2);
}

Rect16 Translate(const Rect16& rectangle, int deltaX, int deltaY)
{
    Rect16 translated;
    translated.Set(static_cast<short>(rectangle.left + deltaX), static_cast<short>(rectangle.top + deltaY),
        static_cast<short>(rectangle.right + deltaX), static_cast<short>(rectangle.bottom + deltaY));
    return translated;
}

constexpr int WorldImagePadding = 5;
constexpr int ProjectionYMultiplier = 181;
constexpr int ProjectionFractionBits = 8;
constexpr unsigned char DefaultImageOpacity = 100;

struct WorldImageDrawState : TaggedArgumentList
{
    unsigned char mode;
    unsigned char opacity;
    unsigned short option;
    unsigned short flags;
};

Rect16 ExpandImageBounds(const Rect32& bounds)
{
    Rect16 expanded;
    expanded.left = static_cast<short>(bounds.left - WorldImagePadding);
    expanded.top = static_cast<short>(bounds.top - WorldImagePadding);
    expanded.right = static_cast<short>(bounds.right + WorldImagePadding);
    expanded.bottom = static_cast<short>(bounds.bottom + WorldImagePadding);
    return expanded;
}

Rect16 PlaceImageBounds(const Point32& screenPosition, const Rect16& expanded, const Rect32& frameBounds)
{
    int centerX = (frameBounds.left + frameBounds.right) / 2;
    int centerY = (frameBounds.top + frameBounds.bottom) / 2;
    Rect16 placed;
    placed.Set(screenPosition.x + expanded.left, screenPosition.y + expanded.top,
        screenPosition.x + expanded.right, screenPosition.y + expanded.bottom);
    Rect16 centered;
    centered.Set(placed.left - centerX, placed.top - centerY, placed.right - centerX, placed.bottom - centerY);
    return centered;
}

Point32 ProjectWorldImagePosition(Point32 position)
{
    int elevation = g_world->SampleHeight(&position);
    position.y = (position.y * ProjectionYMultiplier >> ProjectionFractionBits) - elevation;
    Point32 screenPosition;
    ZoomMapView* view = g_zoomMapView;
    view->ScalePointToZoomMap(&screenPosition, &position);
    screenPosition.x += view->screenOrigin.x;
    screenPosition.y += view->screenOrigin.y;
    return screenPosition;
}
}

WorldImageControl::WorldImageControl(int x, int y, void* image)
    : CUIControl(GetZoomMapWindow(), nullptr, CONTROL_FLAGS, 0, 0, nullptr),
      worldX(x),
      worldY(y),
      image(static_cast<CVXImage*>(image)),
      imageColumn(0),
      imageRow(0)
{
    Point32 anchor = ProjectToScreen(x, y);
    Rect16 frame = GetExpandedFrame(this->image);
    Point32 center = GetFrameCenter(this->image);
    Rect16 placed = Translate(frame, anchor.x, anchor.y);
    Rect16 centered = Translate(placed, -center.x, -center.y);
    CWindow::SetBounds(&centered, 1, 0);
}

void WorldImageControl::SetWorldPosition(const Point32* position)
{
    Point32 screenPosition = ProjectWorldImagePosition(*position);
    Rect32 firstBounds;
    Rect16 expanded = ExpandImageBounds(*image->GetFrameBounds(&firstBounds));
    Rect32 secondBounds;
    const Rect32* frameBounds = image->GetFrameBounds(&secondBounds);
    Rect16 centered = PlaceImageBounds(screenPosition, expanded, *frameBounds);
    SetBounds(&centered, 1, 0);
}

void WorldImageControl::SetImageFrame(unsigned int column, unsigned int row)
{
    imageColumn = column;
    imageRow = row;
}

int WorldImageControl::HandleEvent(void* event)
{
    return CUIControl::HandleEvent(event);
}

void WorldImageControl::Draw(void* renderer, Rect16* bounds)
{
    WorldImageDrawState state = {};
    state.opacity = DefaultImageOpacity;
    AppendActionArguments(&state);
    image->SetOffset(imageColumn, imageRow);
    image->DrawWithOptions(renderer, CWindow::bounds[0], CWindow::bounds[1], &state);
}
