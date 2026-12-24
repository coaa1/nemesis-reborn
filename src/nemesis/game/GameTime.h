#pragma once
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CFile;
class CVXPersistStream;

#pragma pack(push, 2)
class GameTime : public CVXPersistent
{
public:
    virtual void Persist(CVXPersistStream* stream);
    GameTime();
    void AdvanceTo(unsigned int targetTime);
    const char* Initialize(unsigned int initialTime);
    void Pause();
    void Resume();
    void Update(unsigned int currentTime);
    const char* Dump(CFile* output);
    int BeginTick(int duration, int adjustment);
    int IsTickLimitExceeded();

    unsigned int paused;
    int gameSpeed;
    unsigned int lastTime;
    unsigned int currentTime;
    unsigned int tickStart;
    unsigned int tickEnd;
    unsigned int gameTime;
    unsigned int gameTimeTickStart;
    unsigned int gameTimeTickEnd;
    unsigned int tickCount;
};
#pragma pack(pop)

extern unsigned int g_tickLimit;
