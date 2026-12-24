#include "ui/MapNoteMarker.h"

#include "game/MapNotes.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptNotes.h"
#include "graphics/VXImage.h"
#include "ui/WorldImageControl.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
const unsigned int kMapNoteAnimationEvent = 0x29007600;
const unsigned int kMapNoteAnimationDelay = 100;
const int kMapNoteExplorationRadius = 300;
const unsigned int kPlayerMaskBitCount = 32;
const int kUnsetMapNoteCoordinate = -1;
}

MapNoteMarker::MapNoteMarker(stl::string name, CVXImage* markerImage)
    : WorldImageControl(g_activeNotes->notes[name].location, markerImage)
{
    noteName = name;
}

int MapNoteMarker::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == kMapNoteAnimationEvent)
    {
        if (g_activeNotes->notes.find(noteName) == g_activeNotes->notes.end())
        {
            delete this;
            return 0;
        }

        PostNotification(this, kMapNoteAnimationEvent, 0, 0, kMapNoteAnimationDelay);
        const int rowCount = image->GetCellHeight();
        SetImageFrame(imageColumn, (static_cast<int>(imageRow) + 1) % rowCount);
        Invalidate(nullptr, 1);
    }

    return WorldImageControl::HandleEvent(event);
}

void CreateCurrentMapNoteMarkers()
{
    for (const auto& entry : g_activeNotes->notes)
    {
        const MapNoteData& note = entry.second;
        if (note.location.x == kUnsetMapNoteCoordinate || note.location.y == kUnsetMapNoteCoordinate ||
            note.mapName != g_game->mapName)
        {
            continue;
        }

        CVXImage* image;
        if (!LoadRLEImage(note.icon.c_str(), &image) && image)
        {
            MapNoteMarker* marker = new MapNoteMarker(entry.first, image);
            marker->PostNotification(marker, kMapNoteAnimationEvent, 0, 0, kMapNoteAnimationDelay);
        }

        const unsigned int playerIndex = static_cast<unsigned int>(g_game->currentPlayer - g_game->players);
        g_world->explorationMap->AddExploration(
            note.location.x, note.location.y, kMapNoteExplorationRadius, 1u << (playerIndex % kPlayerMaskBitCount));
    }
}
