#pragma once
#include "stl/deque.h"

class CVXPersistStream;
struct ScriptSquadList;
class SquadList;

#pragma pack(push, 2)
// Nullable owning wrapper around an unsigned-integer deque of packed squad identifiers.
class SquadList
{
public:
    void Clear();
    stl::deque<unsigned int>::iterator GetBegin() const;
    stl::deque<unsigned int>::iterator GetEnd() const;
    operator stl::deque<unsigned int>*() const { return squads; }
    stl::deque<unsigned int>* operator->() const { return squads; }
    SquadList& operator=(stl::deque<unsigned int>* list)
    {
        squads = list;
        return *this;
    }
    stl::deque<unsigned int>** operator&()
    {
        return &squads;
    }

    stl::deque<unsigned int>* squads;
};

// Region squad enumeration callback context containing reference player and enemy count.
class EnemySquadCounter
{
public:
    int CountEnemySquad(unsigned int packedId, int argument2, unsigned int argument3, int argument4, unsigned int argument5);

    unsigned int playerIndex;
    unsigned int count;
};

// Script squad-list record containing owned deque, iteration cursor, and unidentified trailing word; size inferred from accesses.
struct ScriptSquadList
{
    unsigned short GetCurrentSquadId() const;

    SquadList squads;
    stl::deque<unsigned int>::iterator current;
    unsigned int valid;
};

// Identifier of a squad as script functions pass it on.
struct SquadReference
{
    explicit SquadReference(unsigned short squadId) : id(squadId)
    {
    }

    unsigned short id;
};

// Identifies a squad: the player in one part of the number, the squad's index in the other.
struct SquadId
{
    explicit SquadId(unsigned short packedId)
    {
        value = packedId;
    }

    unsigned short value;
};

// Identifies a squad by one packed number, handed around by value.
struct SquadKey
{
    explicit SquadKey(unsigned int packedId)
    {
        *reinterpret_cast<unsigned short*>(bytes) = static_cast<unsigned short>(packedId);
    }

    unsigned char bytes[2];
};

// Identifies a squad by one packed number, handed around by value.
struct SquadCode
{
    explicit SquadCode(unsigned int packedId)
    {
        *reinterpret_cast<unsigned short*>(this) = static_cast<unsigned short>(packedId);
    }

    unsigned char number;
    unsigned char player;
};
#pragma pack(pop)

void InitializeSharedEmptySquadIterator();
void InitializeSquadListRegistry();
void DestroySquadListRegistry();
int AllocateSquadList();
ScriptSquadList* GetSquadList(int index);
void ReleaseSquadList(int index);
void AppendSquadToList(int index, unsigned int squad);
void PersistSquadLists(CVXPersistStream* archive);

extern ScriptSquadList* g_squadListsBegin;
extern ScriptSquadList* g_squadListsEnd;
extern ScriptSquadList* g_squadListsCapacityEnd;
