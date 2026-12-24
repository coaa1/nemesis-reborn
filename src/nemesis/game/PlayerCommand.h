#pragma once
#include "game/CommandSubmission.h"
#include "resource/PersistStream.h"

class CVXCmdBase;
class CVXPersistStream;

#pragma pack(push, 2)
class CVXCmdPlayerSurrender : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
};

class CVXDiplomacyChange : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXDiplomacyChange() : player1(-1), player2(-1), relations(0), allied(0)
    {
    }

    int player1;
    int player2;
    int relations;
    unsigned int allied;
};

class CVXNetworkSplit : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXNetworkSplit() : forget_mask(0)
    {
    }

    int forget_mask;
};

class CVXPlayerWantsToQuit : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXPlayerWantsToQuit();
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXPlayerWantsToQuit() : player_to_quit(-1), player(-1)
    {
    }

    int player_to_quit;
    int player;
};
#pragma pack(pop)

CVXCmdBase* CreatePlayerWantsToQuit();

extern const char* g_diplomacyChangeClassName;
extern const char* g_playerWantsToQuitClassName;
extern const char* g_networkSplitClassName;
extern const char* const kPlayerSurrenderCommandClassName;
