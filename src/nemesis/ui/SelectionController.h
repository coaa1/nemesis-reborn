#pragma once
#include "base/Geometry.h"
#include "game/PlayerState.h"
#include "world/MapObject.h"
#include "world/World.h"

class CVXItem;
class CVXMapObj;
class CVXScriptObj;
class CVXUnit;
class GameSoundManager;
struct ObjectPlayerQueryMasks;
class ObjectSelection;
class PlayerSelection;
class Point32;
class Rect32;
struct RectangleSelectionCollector;
class TaggedRecordQueue;
class WindowEventDispatcher;

#pragma pack(push, 2)
// Projected rectangle and destination for selectable object identifiers.
struct RectangleSelectionCollector
{
    void CollectSelectableObjectsInRectangle(int left, int top, int right, int bottom);

    Rect32 bounds;
    PlayerSelection* selection;
};

// Object visitor referencing projected selection bounds and identifier output; minimum observed size.
class RectangleSelectionVisitor
{
public:
    bool CollectObject(CVXMapObj* object);

    ObjectPlayerQueryMasks masks;
    RectangleSelectionCollector* selection;
};
#pragma pack(pop)

void PlaySelectionSound(CVXMapObj* object);
void PlayUnitTalkSound(CVXUnit* unit);
unsigned int IsSelectableObject(CVXMapObj* object);
bool CanTargetVisibleObjectAtExploredPoint(CVXMapObj* object, const Point32* position);
bool CompareObjectHandlesDescending(const CVXMapObj* first, const CVXMapObj* second);
int IsLivingLocalPlayerUnit(CVXMapObj* object, unsigned int context);
bool HasMatchingCommandForSelection(ObjectSelection* selection, Point32* position, int controlPressed);
bool CompareResolvedRatiosAscending(const unsigned short* leftId, const unsigned short* rightId);
unsigned int EncodeResolvedRatioDescendingComparison(const unsigned short* leftId, const unsigned short* rightId);
bool CompareUnitLevelsAscending(const unsigned short* leftId, const unsigned short* rightId);
bool CompareUnitLevelsDescending(const unsigned short* leftId, const unsigned short* rightId);
void SubmitControllerStateEventUnlessSuppressed();
void NotifySelectedObjectItemRemoved(CVXScriptObj* object, CVXItem* item);
void NotifySelectedObjectItemAdded(CVXScriptObj* object, CVXItem* item);
void SelectParty();

extern const char* g_classNameCVXCmdUseItem;
extern int g_lastActivatedShortcutDigit;
extern int g_userInputViewDontChangeLimit;
extern int g_userInputCenterSelectionWaitTime;
extern int g_suppressNextControllerStateEvent;
extern unsigned int g_lastShortcutActivationTime;
extern GameSoundManager* g_soundManager;
extern int g_clickSelectDebugEnabled;
extern TaggedRecordQueue* g_eventDispatcher;
extern WindowEventDispatcher* g_keyboardInput;
