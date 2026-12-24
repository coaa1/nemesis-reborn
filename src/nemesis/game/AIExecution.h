#pragma once
#include "stl/vector.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"

struct AIExecutionOrder;
class CExecutionAI;
class CVXAI;
class CVXPersistStream;

#pragma pack(push, 2)
// Tagged execution order containing subject, type-dependent payload, training count, and priority.
struct AIExecutionOrder
{

    unsigned short type;
    short subjectId;
    unsigned int payload;
    unsigned char trainingCount;
    short priority;
};

// Polymorphic AI order manager with free slots, ranking origin, and owner.
class CExecutionAI
{
public:
    virtual ~CExecutionAI();
    CExecutionAI(CVXAI* owner);
    void Persist(CVXPersistStream* archive);
    void Update();
    void RemoveOrder(short orderIndex);
    int RemoveSquadOrder(unsigned int squadId);
    int IsOrderPreferred(const AIExecutionOrder* candidate, const AIExecutionOrder* previous);
    void ExecuteOrder(AIExecutionOrder* order);

    stl::vector<AIExecutionOrder> todo;
    short firstFree;
    int originX;
    int originY;
    CVXAI* owner;
};
#pragma pack(pop)

void RemoveExecutionOrderForPackedSquad(unsigned int packedSquadId);
int AddAIExecutionOrder(CExecutionAI* executionAI, unsigned int priority, unsigned int type, unsigned int subjectId, unsigned int value, unsigned char option);
int RegisterAIExecutionScripts();
