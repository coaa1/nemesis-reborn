#pragma once
#include "stl/vector.h"
#include "game/CommandSubmission.h"
#include "game/PlayerState.h"
#include "resource/PersistStream.h"

class CVXCmdBase;
class CVXPersistStream;
class PlayerSelection;

#pragma pack(push, 2)
class CVXCmdSelAdd : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXCmdSelAdd()
    {
    }
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdSelAdd() : CVXCmdBase(), handles()
    {
    }

    stl::vector<unsigned short> handles;
};

class CVXCmdSelFilter : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    CVXCmdSelFilter() : CVXCmdBase()
    {
    }
};

class CVXCmdSelRemove : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXCmdSelRemove()
    {
    }
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdSelRemove() : CVXCmdBase(), handles()
    {
    }

    stl::vector<unsigned short> handles;
};

class CVXCmdSelSetNum : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);

    unsigned char number;
};

class CVXCmdSelShortcut : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);

    unsigned char number;
    unsigned char add;
};

// Ten player selection shortcuts.
struct PlayerSelectionShortcuts
{
    PlayerSelection& Get(unsigned int index)
    {
        switch (index)
        {
        case 0: return shortcuts[0];
        case 1: return shortcuts[1];
        case 2: return shortcuts[2];
        case 3: return shortcuts[3];
        case 4: return shortcuts[4];
        case 5: return shortcuts[5];
        case 6: return shortcuts[6];
        case 7: return shortcuts[7];
        case 8: return shortcuts[8];
        default: return shortcuts[9];
        }
    }

    PlayerSelection shortcuts[10];
};
#pragma pack(pop)

extern const char* const kSelectionFilterCommandClassName;
extern const char* const kSelectionAddCommandClassName;
extern const char* g_classNameCVXCmdSelRemove;
extern const char* g_classNameCVXCmdSelShortcut;
extern const char* g_classNameCVXCmdSelSetNum;
extern const char kSelectionObjectXmlTag[2];
