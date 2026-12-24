#include "ui/ScriptMap.h"

#include "base/Geometry.h"
#include "editor/MapEditorGame.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "ui/BasicGame.h"
#include "ui/MapViewportWindow.h"
#include "ui/MiniMapWindow.h"
#include "ui/MinimapTerrainRenderer.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"

#include "stl/string.h"

namespace
{
enum
{
    ScriptVoid = 0,
    ScriptRectangle = 8,
    ScriptStringValue = 11,
    MiniMapImageSize = 256,
    EnlargedMiniMapImageSize = 512,
    MiniMapHorizontalBorder = 16,
    MiniMapVerticalBorder = 35
};

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}
}

int Script_SetMiniMapRect(ScriptStack& stack)
{
    const Rect32 requestedBounds = stack.Pop<Rect32>();
    g_miniMapWindowBounds.bottom = static_cast<short>(requestedBounds.bottom);
    g_miniMapWindowBounds.left = static_cast<short>(requestedBounds.left);
    g_miniMapWindowBounds.top = static_cast<short>(requestedBounds.top);
    g_miniMapWindowBounds.right = static_cast<short>(requestedBounds.right);

    const Rect16* viewportBounds = reinterpret_cast<const Rect16*>(g_mapViewport->bounds);
    TranslateRectangleIntoBounds(&g_miniMapWindowBounds, viewportBounds);
    viewportBounds = reinterpret_cast<const Rect16*>(g_mapViewport->bounds);
    if (g_miniMapWindowBounds.left < viewportBounds->left)
        g_miniMapWindowBounds.left = viewportBounds->left;
    short clampedTop = g_miniMapWindowBounds.top;
    if (clampedTop < viewportBounds->top)
    {
        clampedTop = viewportBounds->top;
        g_miniMapWindowBounds.top = clampedTop;
    }
    if (g_miniMapWindowBounds.right > viewportBounds->right)
        g_miniMapWindowBounds.right = viewportBounds->right;
    if (g_miniMapWindowBounds.bottom > viewportBounds->bottom)
        g_miniMapWindowBounds.bottom = viewportBounds->bottom;

    if (!g_miniMapWindow)
        return 0;

    const int imageSize = g_miniMapWindow->enlarged ? EnlargedMiniMapImageSize : MiniMapImageSize;
    g_miniMapWindowBounds.right =
        static_cast<short>(g_miniMapWindowBounds.left + imageSize + MiniMapHorizontalBorder);
    g_miniMapWindowBounds.bottom = static_cast<short>(clampedTop + imageSize + MiniMapVerticalBorder);
    TranslateRectangleIntoBounds(&g_miniMapWindowBounds, viewportBounds);
    g_miniMapWindow->SetBounds(&g_miniMapWindowBounds, 1, 1);
    return 0;
}

int RegisterMiniMapScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_MiniMap), "MiniMap", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_SetMiniMapRect),
        "SetMiniMapRect", ScriptVoid, 1, ScriptRectangle);
    return 0;
}

int Script_ToggleZoomMap(ScriptStack& stack)
{
    g_zoomMap->Toggle();
    return 0;
}

int Script_HideZoomMap(ScriptStack& stack)
{
    g_zoomMap->Hide();
    return 0;
}

int Script_ShowZoomMap(ScriptStack& stack)
{
    g_zoomMap->Show();
    return 0;
}

int RegisterZoomMapScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_BuildMiniMap),
        "BuildMiniMap", ScriptVoid, 1, ScriptStringValue);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ToggleZoomMap), "ToggleZoomMap", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ShowZoomMap), "ShowZoomMap", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_HideZoomMap), "HideZoomMap", ScriptVoid, 0);
    return 0;
}

int Script_BuildMiniMap(ScriptStack& stack)
{
    ScriptString* filename = stack.PopString();
    BuildMiniMapFromScene(stl::string(filename->text));
    ReleaseScriptString(filename);
    return 0;
}
