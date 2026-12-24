#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "game/GameSettings.h"
#include "game/Settlement.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class CVXScriptable;
class CVXSettlement;
class FixedStringPair;
class TVXBasicGameSettings;

#pragma pack(push, 2)
// Two fixed 256-byte strings holding bonus display name and script path.
class FixedStringPair
{
public:
    FixedStringPair* Assign(const FixedStringPair* source);
    FixedStringPair& operator=(const FixedStringPair& source)
    {
        return *Assign(&source);
    }

    char displayName[256];
    char scriptPath[256];
};

class CVXPlayerBonus : public CVXScriptable, virtual public CObject
{
public:
    virtual ~CVXPlayerBonus();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPlayerBonus();
    void StartPlayerBonusScript(unsigned int playerId, stl::string scriptName, CVXSettlement* settlement);
    void InitializePlayerBonuses(TVXBasicGameSettings* mapSettings);
    explicit CVXPlayerBonus(bool forLoading) : CVXScriptable() {}

    stl::vector<stl::string> bonusScripts;
};
#pragma pack(pop)

void* CreateCVXPlayerBonus();
bool CompareBonusScriptNames(FixedStringPair left, FixedStringPair right);
void EnumerateBonusScripts(stl::vector<FixedStringPair>* scripts);
void CompileBonusScript(stl::string scriptName);

extern const char* g_playerBonusClassName;
