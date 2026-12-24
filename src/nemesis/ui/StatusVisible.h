#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/AnnouncementTable.h"
#include "game/PlayerScripts.h"
#include "graphics/Font.h"
#include "world/Visible.h"

class AnnouncementTable;
class CFont;
class CVXTeamStatus;
class Point32;
class VisibleSortNode;

#pragma pack(push, 2)
class CVXScoreVisible : public CVXVisible, virtual public CObject
{
public:
    virtual ~CVXScoreVisible();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXScoreVisible(CVXTeamStatus* owner);
    void RefreshScores();
    void UpdateLayout();
    void DrawScores(void* surface, Point32* origin);

    CVXTeamStatus* teamStatus;
    unsigned int playerScores[8];
    unsigned int teamScores[8];
    unsigned int playerScoreX[8];
    unsigned int teamScoreX[8];
    unsigned int lastScoreUpdateTime;
    unsigned int activePlayerCount;
    CFont* font;
    VisibleSortNode sortNode;
};

class CVXStatusVisible : public CVXVisible, virtual public CObject
{
public:
    virtual ~CVXStatusVisible();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXStatusVisible(CVXTeamStatus* owner);
    int CountDisplayLines();
    void UpdateLayout();
    void DrawStatusText(void* surface, const Point32* origin);

    CVXTeamStatus* teamStatus;
    CFont* font;
    VisibleSortNode sortNode;
    int displayLineCount;
    int showDetails;
};

// Stores one unsigned word supplied at construction.
struct StoredUnsignedWord
{
    StoredUnsignedWord(unsigned int initialWord);

    unsigned int value;
};
#pragma pack(pop)

void RefreshTeamStatusDisplay();

extern const void* const kScoreVisibleVirtualTable[];
extern const void* const kStatusVisibleVirtualTable[];
extern const char* g_scoreVisibleClassName;
extern const char* g_cvxStatusVisibleClassName;
extern AnnouncementTable g_playerAnnouncementTables[];
extern CFont* g_statusFont;
