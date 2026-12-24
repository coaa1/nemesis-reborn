#include "game/Squad.h"

#include "base/StandardContainers.h"
#include "game/ArmySquad.h"
#include "game/ScriptAI.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"

#include "stl/deque.h"
#include "stl/memory.h"

namespace
{
const int SquadListCapacity = 1024;

enum
{
    PlayerIndexMask = 15,
    SquadIndexMask = 4095,
    SquadIndexShift = 4,
    AlliedDiplomacyFlag = 1,
    EmptyIteratorInitialized = 1
};

const unsigned char kEmptyIteratorInitialized = 1;

union SerializedSquadIdentifier
{
    unsigned int value;
    unsigned short identifier;
};
}

int EnemySquadCounter::CountEnemySquad(unsigned int packedId, int, unsigned int, int, unsigned int)
{
    ArmySquad* squad = GetPlayerSquad(packedId & PlayerIndexMask,
                                     (packedId >> SquadIndexShift) & SquadIndexMask);
    const int referencePlayer = g_game->players[playerIndex].playerIndex;
    const unsigned int squadPlayer = squad->id & PlayerIndexMask;
    if (!(g_game->players[squadPlayer].diplomacyFlags[referencePlayer] & AlliedDiplomacyFlag))
    {
        ++count;
    }
    return 0;
}

unsigned short ScriptSquadList::GetCurrentSquadId() const
{
    return static_cast<unsigned short>(*current);
}

void SquadList::Clear()
{
    delete squads;
    squads = nullptr;
}

stl::deque<unsigned int>::iterator SquadList::GetBegin() const
{
    return squads ? squads->begin() : g_emptyUintDequeIterator;
}

stl::deque<unsigned int>::iterator SquadList::GetEnd() const
{
    return squads ? squads->end() : g_emptyUintDequeIterator;
}

void InitializeSharedEmptySquadIterator()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & kEmptyIteratorInitialized))
    {
        g_emptyUintDequeIteratorInitializationFlags |= kEmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

#pragma optimize("", off)
void InitializeSquadListRegistry()
{
    g_squadListsBegin = nullptr;
    g_squadListsEnd = nullptr;
    g_squadListsCapacityEnd = nullptr;
    g_squadListsBegin = stl::allocator<ScriptSquadList>().allocate(SquadListCapacity);
    g_squadListsEnd = g_squadListsBegin;
    g_squadListsCapacityEnd = g_squadListsBegin + SquadListCapacity;

    SquadList emptyList = {nullptr};
    ScriptSquadList emptyRecord;
    emptyRecord.squads = nullptr;
    emptyRecord.valid = 0;
    emptyRecord.current = emptyList.GetBegin();
    emptyList.GetEnd();
    g_squadListsEnd = stl::uninitialized_fill_n(g_squadListsBegin, SquadListCapacity, emptyRecord);
    atexit(DestroySquadListRegistry);
}
#pragma optimize("", on)

void DestroySquadListRegistry()
{
    for (ScriptSquadList* list = g_squadListsBegin; list != g_squadListsEnd; ++list)
    {
        delete list->squads;
    }
    if (g_squadListsBegin)
    {
        stl::allocator<ScriptSquadList>().deallocate(
            g_squadListsBegin, g_squadListsCapacityEnd - g_squadListsBegin);
    }
}

int AllocateSquadList()
{
    const int count = g_squadListsEnd - g_squadListsBegin;
    for (int index = 0; index < count; ++index)
    {
        ScriptSquadList& list = g_squadListsBegin[index];
        if (list.valid)
        {
            continue;
        }
        list.valid = 1;
        list.current = list.squads ? list.squads->begin() : g_emptyUintDequeIterator;
        return index;
    }
    return -1;
}

ScriptSquadList* GetSquadList(int index)
{
    if (index < 0 || index >= g_squadListsEnd - g_squadListsBegin)
    {
        return nullptr;
    }
    return &g_squadListsBegin[index];
}

void ReleaseSquadList(int index)
{
    if (index < 0 || index >= g_squadListsEnd - g_squadListsBegin)
    {
        return;
    }
    ScriptSquadList& list = g_squadListsBegin[index];
    delete list.squads;
    list.squads = nullptr;
    list.valid = 0;
}

void AppendSquadToList(int index, unsigned int squad)
{
    if (index < 0 || index >= g_squadListsEnd - g_squadListsBegin)
        return;

    ScriptSquadList* list = &g_squadListsBegin[index];
    if (!list)
        return;

    if (!list->squads)
        list->squads = new stl::deque<unsigned int>;

    if (list->squads)
        list->squads->push_back(squad);
}

void PersistSquadLists(CVXPersistStream* archive)
{
    PersistTagScope listsScope(archive, "squadlists");
    for (int listIndex = 0; listIndex < g_squadListsEnd - g_squadListsBegin; ++listIndex)
    {
        PersistTagScope listScope(archive, "squadlist");
        ScriptSquadList& list = g_squadListsBegin[listIndex];
        archive->SerializeUnsignedInt(&list.valid, "valid");

        unsigned int count;
        if (!archive->loading)
        {
            count = list.squads ? static_cast<unsigned int>(list.squads->size()) : 0;
            archive->SerializeInt(&count, "count");
            if (list.squads)
            {
                for (auto iterator = list.squads->begin(); iterator != list.squads->end(); ++iterator)
                    archive->SerializeUShort(&*iterator, "squad");
            }
        }
        else
        {
            if (list.squads)
            {
                delete list.squads.squads;
                list.squads = nullptr;
            }
            archive->SerializeInt(&count, "count");
            while (count--)
            {
                SerializedSquadIdentifier squad;
                squad.identifier = 0;
                archive->SerializeUShort(&squad.identifier, "squad");
                if (!list.squads)
                    list.squads = new stl::deque<unsigned int>;

                list.squads->push_back(squad.value);
            }
        }

        if (!list.valid || !list.squads)
            continue;

        XmlTagScope iteratorScope(archive, "iter");
        unsigned int index;
        if (!archive->loading)
        {
            index = 0;
            for (auto iterator = list.squads->begin(); iterator != list.squads->end(); ++iterator)
            {
                if (iterator == list.current)
                    break;
                ++index;
            }
            archive->SerializeInt(&index, "index");
        }
        else
        {
            archive->SerializeInt(&index, "index");
            list.current = list.squads->begin();
            for (; index != 0; --index)
                ++list.current;
        }
    }
}
