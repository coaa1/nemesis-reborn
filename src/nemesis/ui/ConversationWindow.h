#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "engine/Conversation.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Dialog.h"
#include "ui/TextControl.h"

class CUIControl;
class CUITextW;
class CVXMapObj;
class CVXUnit;
class ConversationData;
class ConversationPhrase;
class ConversationWindow;
class IndexedResourceReader;
class Point16;
class Point32;
class Rect16;
class Rect32;
class SharedBitmap;

#pragma pack(push, 2)
class ConversationWindow : public InterfaceDialog
{
public:
    virtual ~ConversationWindow();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    ConversationWindow(int horizontalPlacement, int verticalPlacement);
    int InitializeConversation(const char* key);
    const char* SetActor(const char* name, CVXUnit* actor, const char* iconPath, const char* description);
    int HasActor(CVXUnit* actor);
    int FocusActors();
    void AppendPhraseCandidate(stl::vector<unsigned int>* output, unsigned int phraseIndex, int previousPhraseIndex);
    void ResolvePhraseCandidates(stl::vector<unsigned int>* candidates, int phraseIndex, int selectionMode, stl::string names);
    int AddPhraseText(Point16* position, unsigned int color, const ConversationPhrase* phrase, unsigned int controlId, int useChoiceText);
    void ExecutePhraseScripts(int previousPhrase, int phraseIndex);
    void RebuildConversationControls();
    void FinishConversation();
    stl::string& GetConversationName() { return conversation.xmlHandler.name; }
    __declspec(property(get=GetConversationName)) stl::string conversationName;
    int& GetRestoreViewport() { return conversation.xmlHandler.restoreView; }
    __declspec(property(get=GetRestoreViewport)) int restoreViewport;
    stl::vector<stl::string>& GetActorNames() { return conversation.xmlHandler.actors; }
    __declspec(property(get=GetActorNames)) stl::vector<stl::string> actorNames;
    stl::vector<ConversationPhrase>& GetPhrases() { return conversation.xmlHandler.phrases; }
    __declspec(property(get=GetPhrases)) stl::vector<ConversationPhrase> phrases;
    const stl::string& GetConversationName() const { return conversation.xmlHandler.name; }
    int GetRestoreViewport() const { return conversation.xmlHandler.restoreView; }
    const stl::vector<stl::string>& GetActorNames() const { return conversation.xmlHandler.actors; }
    const stl::vector<ConversationPhrase>& GetPhrases() const { return conversation.xmlHandler.phrases; }

    SharedBitmap* smallImage;
    Rect32 smallInner;
    Rect32 smallOuter;
    SharedBitmap* largeImage;
    Rect32 largeInner;
    Rect32 largeOuter;
    SharedBitmap* activeImage;
    Rect32 activeInner;
    Rect32 activeOuter;
    SharedBitmap* portrait;
    Rect32 captionRect;
    Rect32 imageRect;
    IndexedResourceReader* captionFont;
    IndexedResourceReader* bodyFont;
    int pauseGame;
    unsigned int savedViewLock;
    int inputWasEnabled;
    CUITextW* hoveredChoice;
    ConversationData conversation;
    stl::vector<CVXUnit*> actors;
    stl::vector<SharedBitmap*> speakerPortraits;
    stl::vector<stl::string> actorDescriptions;
    SharedBitmap* defaultPortrait;
    stl::string defaultSpeakerText;
    Rect32 savedViewBounds;
    int currentPhraseIndex;
    int previousPhraseIndex;
    stl::vector<unsigned int> phraseCandidates;
    Point32 actorCenter;
    int finished;
};
#pragma pack(pop)

int HasConversationWindows();
void DestroyConversationWindows();
void FreeConversationTextBuffer(CUIControl* control);

extern const char g_conversationFinishedSuffix[12];
extern const char kConversationInitialTextTerminator;
extern stl::list<ConversationWindow*> g_conversationWindows;
extern CVXMapObj* g_conversationSpeaker;
