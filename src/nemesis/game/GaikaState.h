#pragma once
#include "game/GameSettings.h"
#include "resource/PersistStream.h"

class CVXAI;
class CVXPersistStream;
struct LAIKA;

#pragma pack(push, 2)
// AI GAIKA state record containing identifier, strategy, flags, and priority.
struct LAIKA
{
    unsigned int IsExplored();
    void Persist(CVXPersistStream* archive);

    unsigned short gaikaId;
    unsigned short flags;
    unsigned short strategy;
    unsigned int strategyData;
    unsigned int lastSeen;
    int priority;
};

// Packed persistent AI GAIKA record containing flags, strategy, enemies, last-seen value, and priority.
class AIGaikaState
{
public:
    void Persist(CVXPersistStream* archive)
    {
        LAIKA state;
        state.gaikaId = gaika;
        state.flags = flags;
        state.strategy = strat;
        state.strategyData = static_cast<unsigned int>(enemies);
        state.lastSeen = static_cast<unsigned int>(lastSeen);
        state.priority = priority;
        state.Persist(archive);
        gaika = state.gaikaId;
        flags = state.flags;
        strat = state.strategy;
        enemies = static_cast<int>(state.strategyData);
        lastSeen = static_cast<int>(state.lastSeen);
        priority = state.priority;
    }

    unsigned short gaika;
    unsigned short flags;
    unsigned short strat;
    int enemies;
    int lastSeen;
    int priority;
};

// Per-player GAIKA record containing behavioral flags and last-seen value.
struct GaikaKnowledgeRecord
{
    unsigned int IsRevealed()
    {
        constexpr unsigned short RevealedFlag = 4;
        return this && (HasEnabledGameSettingsFlag() || (flags & RevealedFlag) != 0);
    }

    unsigned short gaikaId;
    unsigned short flags;
    unsigned short strategy;
    unsigned int rememberedEvaluation;
    unsigned int lastSeen;
    int priority;
};
#pragma pack(pop)

CVXAI* GetPlayerGaikaKnowledgeTable(int playerIndex);
