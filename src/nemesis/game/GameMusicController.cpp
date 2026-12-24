#include "game/GameMusicController.h"

#include "game/GameSoundManager.h"
#include "resource/HPFileSystem.h"
#include "ui/SelectionController.h"

#include "stl/string.h"

namespace
{
const unsigned int playlistSoundPriority = 500;
const unsigned int playlistSoundCategory = 1;
const int playlistSoundCoordinate = -1;
const unsigned int playlistSoundFlags = 0;
const unsigned int playlistSoundVolume = 100;
}

const char* __stdcall PlayPlaylistSound(stl::string filename)
{
    if (!g_soundManager)
    {
        return g_rleMappingError;
    }

    return g_soundManager->PlaySound(filename.c_str(), playlistSoundPriority, playlistSoundCategory,
        playlistSoundCoordinate, playlistSoundCoordinate, playlistSoundFlags, playlistSoundVolume);
}
