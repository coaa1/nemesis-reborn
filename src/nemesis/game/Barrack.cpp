#include "game/Barrack.h"

#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptQueries.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/NotificationManager.h"
#include "world/MapObject.h"

#include "stl/map.h"
#include "stl/string.h"

namespace
{
ScriptClassDefinition* FindBarracksClass(const char* name)
{
    CVXSCRegistry* registry = g_objectClassRegistry;
    stl::map<stl::string, ScriptClassDefinition*>::iterator entry;
    {
        stl::string key(name, name + strlen(name));
        entry = registry->classes.find(key);
    }
    return entry == registry->classes.end() ? nullptr : entry->second;
}
}

void* CreateBarrack()
{
    return new CVXBuilding;
}

const char* CVXBarrack::GetClassName()
{
    return g_cvxBarrackClassName;
}

void* CVXBarrack::CastTo(const char* className)
{
    if (className == g_cvxBarrackClassName)
    {
        return this;
    }
    return CVXBuilding::CastTo(className);
}

CVXMapObj* CVXBarrack::Clone(CVXMapObj** result)
{
    *result = new CVXBarrack(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

void CVXBarrack::Persist(CVXPersistStream* stream)
{
    CVXBuilding::Persist(stream);
    PersistTagScope scope(stream, "barrack");
}

void CVXBarrack::OnScriptFinished(int scriptId, unsigned int result)
{
    GetCommandCount();
    CVXScriptObj::OnScriptFinished(scriptId, result);

    if (g_game->commandTime == 0 || scriptId != 0 || !player ||
        player->playerIndex != g_game->currentPlayer->playerIndex)
    {
        return;
    }

    if (GetCommand(0)->method != "idle")
    {
        return;
    }

    ShowNotification("train completed", "", position.x, position.y, ~0u);
}

int IsBarracks(CVXMapObj* object)
{
    if (!object)
    {
        return 0;
    }
    if (!g_barrackClass)
    {
        g_barrackClass = FindBarracksClass(g_barrackClassName);
    }
    if (g_barrackClass && object->GetSelectionClass()->IsDerivedFrom(g_barrackClass))
    {
        return 1;
    }
    if (!g_rBarracksClass)
    {
        g_rBarracksClass = FindBarracksClass(g_rBarracksClassName);
    }
    if (g_rBarracksClass && object->GetSelectionClass()->IsDerivedFrom(g_rBarracksClass))
    {
        return 1;
    }
    if (!g_cBarracksClass)
    {
        g_cBarracksClass = FindBarracksClass(g_cBarracksClassName);
    }
    if (g_cBarracksClass && object->GetSelectionClass()->IsDerivedFrom(g_cBarracksClass))
    {
        return 1;
    }
    if (!g_iBarracksClass)
    {
        g_iBarracksClass = FindBarracksClass(g_iBarracksClassName);
    }
    return g_iBarracksClass && object->GetSelectionClass()->IsDerivedFrom(g_iBarracksClass) ? 1 : 0;
}
