#include "ui/ConversationWindow.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/BuildingImportDialog.h"
#include "engine/Conversation.h"
#include "engine/Environment.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "game/GameSoundManager.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptUtilities.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "graphics/MemoryDC.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "ui/BasicGame.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/MapView.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
Logger* GetLoggerInline()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

enum
{
    ConversationFocusDistance = 250,
    ConversationProjectionScale = 181,
    ConversationProjectionShift = 8,
    NoConversationPhrase = -1,
    FontResourceType = 13,
    ConversationHiddenFlag = 2,
    ConversationHorizontalInset = 35,
    ConversationVerticalInset = 95,
    ConversationHorizontalAllowance = 71,
    ConversationVerticalAllowance = 31,
    ConversationSectionIndexSize = 32,
    ConversationEntryIndexSize = 128,
    LocalConversationLoadFlags = 2,
    GlobalConversationLoadFlags = 3,
    NoConversationLoadingParameter = -1
};

enum
{
    NoPhraseIndex = -1,
    HorizontalPadding = 71,
    VerticalPadding = 31,
    HorizontalMargin = 35,
    VerticalMargin = 95,
    ConversationClearedWindowFlag = 2,
    ConversationSectionBuckets = 32,
    ConversationEntryBuckets = 128
};

enum
{
    NoPhrase = -1,
    InvalidActorHandle = 0xffff,
    ConversationScriptInstructionLimit = 0x0fffffff
};

enum ConversationSelectionMode
{
    AllAvailablePhrases = 0,
    RandomAvailablePhrase = 1,
    FirstAvailablePhrase = 2,
    NoPhraseSelection = 3,
    CycleAvailablePhrases = 4,
    SequentialThenFirstPhrase = 5,
    SequentialThenRandomPhrase = 6
};

const unsigned int kFailedPhraseCondition = 1u << 23;
const unsigned int kFontResourceType = 13;
const unsigned short kHalfBrightnessMask = 0x7def;
const unsigned int kPortraitCopyExtent = 32000;

void RemoveFailedPhraseCandidates(stl::vector<unsigned int>& candidates)
{
    candidates.erase(stl::remove_if(candidates.begin(), candidates.end(),
        [](unsigned int index) { return (index & kFailedPhraseCondition) != 0; }), candidates.end());
}

unsigned int SelectAvailablePhrase(stl::vector<unsigned int>& candidates, bool random)
{
    RemoveFailedPhraseCandidates(candidates);
    if (candidates.empty())
    {
        return ~0u;
    }
    if (!random)
    {
        return candidates.front();
    }
    int index = g_game->randomGenerators[1].NextInt(0, static_cast<int>(candidates.size()) - 1);
    return candidates[index];
}

stl::string MakePhraseCursorKey(const stl::string& conversationName, int phraseIndex)
{
    char number[256];
    sprintf(number, "%d", phraseIndex);
    return stl::string("/") + conversationName + "/Phrase " + number;
}

enum
{
    kNoPhrase = -1,
    kNoSpeaker = -1,
    kInvalidHandle = 0xffff,
    kConditionInstructionLimit = 0x0fffffff
};

enum
{
    kPhraseTextStyle = 0x00800033,
    kPhraseTextCapacity = 0x4000,
    kPhraseUndoBytes = 0x800,
    kPhraseRightInset = 10,
    kPhraseInitialHeight = 1023,
    kPhraseSpacing = 8,
    kSpeechChannel = 9,
    kSpeechPriority = 1,
    kSpeechVolume = 100
};

unsigned short GetSpeakerHandle(const ConversationWindow& window, int phraseIndex)
{
    if (phraseIndex == kNoPhrase)
        return kInvalidHandle;
    int speakerIndex = window.GetPhrases()[phraseIndex].speakerIndex;
    if (speakerIndex == kNoSpeaker)
        return kInvalidHandle;
    const CVXUnit* speaker = window.actors[speakerIndex];
    return speaker ? speaker->Handle : kInvalidHandle;
}

void LogConditionCompileError(const ConversationPhrase& phrase)
{
    if (!GetLoggerInline()->reportInvalidThread)
        return;
    LogFormatted(GetLoggerInline(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetLoggerInline(), "Condition script for phrase '%s' did not compile!",
        phrase.text.c_str());
}

bool IsPhraseConditionMet(const ConversationWindow& window, int phraseIndex, int previousPhraseIndex)
{
    const ConversationPhrase& phrase = window.GetPhrases()[phraseIndex];
    const char* condition = phrase.conditionScript.c_str();
    if (!*condition)
        return true;

    unsigned int compiledSize = 0;
    const ScriptBytecodeHeader* compiled =
        CompileScriptWithParameterString(condition, "bool, Unit prev_actor, Unit actor", &compiledSize);
    if (!compiled)
    {
        LogConditionCompileError(phrase);
        return false;
    }

    ScriptObjectArgument previousActor = {GetSpeakerHandle(window, previousPhraseIndex), 0};
    ScriptObjectArgument actor = {GetSpeakerHandle(window, phraseIndex), 0};

    // The script writes its answer through a handle; without an answer the phrase stays available.
    bool accepted = true;
    unsigned short resultHandle;
    AllocateAsyncHandle(&resultHandle, &accepted);
    ScriptObjectArgument result = {resultHandle, 0};
    {
        ScriptInterpreter script(compiled, result, previousActor, actor, 1);
        stl::string scriptContext = kDirectorySlashSuffix + window.GetConversationName() + kDirectorySlashSuffix;
        script.ReplaceText(scriptContext.c_str());
        script.Execute(kConditionInstructionLimit, nullptr, 0);
    }
    ReleaseHandle(resultHandle);
    return accepted;
}

enum
{
    kPhraseScriptInstructionLimit = 0x0fffffff,
    kReturnValueCapacity = 256
};

void LogScriptCompileError(const char* format, const ConversationPhrase& phrase)
{
    if (!GetLoggerInline()->reportInvalidThread)
        return;
    LogFormatted(GetLoggerInline(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetLoggerInline(), format, phrase.text);
}

const int PhraseLeftPadding = 5;
const int PhraseBottomPadding = 8;
const unsigned int NormalTextColor = 0x00ffffff;
const unsigned int ChoiceTextColor = 0x0041ff41;
const unsigned int CaptionStyle = 0x03800033;
const int CaptionControlId = 15001;
const int CaptionFrameId = 0x10015;
const unsigned int PhraseControlId = 15000;
const unsigned int TextBufferCapacity = 0x4000;
const unsigned int TextUndoBufferSize = 0x800;
const unsigned int CaptionFrameStyle = 3;

template<class Element>
static Element& ConversationElementAt(stl::vector<Element>& elements, int index)
{
    typename stl::vector<Element>::iterator element = elements.begin();
    stl::advance(element, index);
    return *element;
}

constexpr unsigned int ConversationRefresh = 0x18000010;
constexpr unsigned int PrimaryClick = 0x8111;
constexpr unsigned int AlternateClick = 0x111;
const unsigned int HoverTextColor = 0x00ffff14;
const unsigned int PointerEnter = 0x8001;
const unsigned int PointerLeave = 0x8002;
const unsigned int RebuildNotification = 0x18000010;
const short SpeechChannelId = 9;

CUITextW* AsText(CObject* object)
{
    return object ? static_cast<CUITextW*>(object->CastTo(g_cUITextWClassName)) : nullptr;
}

void RecolorChoice(CUITextW* choice, unsigned int color)
{
    choice->UpdateOptionalTextSettings(&color, nullptr, nullptr);
    choice->Invalidate(nullptr, 1);
}

void EnterPhrase(ConversationWindow& window, unsigned int phraseIndex)
{
    window.previousPhraseIndex = window.currentPhraseIndex;
    window.currentPhraseIndex = phraseIndex;
    window.ExecutePhraseScripts(window.previousPhraseIndex, window.currentPhraseIndex);
    const ConversationPhrase& phrase = window.GetPhrases().at(window.currentPhraseIndex);
    window.ResolvePhraseCandidates(&window.phraseCandidates, window.currentPhraseIndex, phrase.followUp,
        phrase.followUps);
}

constexpr unsigned int ConversationAdvanceMessage = 0x201;
constexpr unsigned int ConversationRefreshNotification = 0x18000010;
}

__declspec(noinline) int HasConversationWindows()
{
    return !g_conversationWindows.empty();
}

void DestroyConversationWindows()
{
    for (auto window = g_conversationWindows.begin(); window != g_conversationWindows.end();)
    {
        ConversationWindow* conversation = *window++;
        delete conversation;
    }
}

ConversationWindow::ConversationWindow(int horizontalPlacement, int verticalPlacement)
    : InterfaceDialog(g_uiRootWindow)
{
    smallImage = AcquireSharedBitmap("gameres/conversations/ConvSmall.bmp", nullptr);
    largeImage = AcquireSharedBitmap("gameres/conversations/ConvLarge.bmp", nullptr);
    IniFile* configuration = new IniFile(
        ConversationSectionBuckets, ConversationEntryBuckets, g_memoryPointerPool, 0);
    configuration->LoadFromFile("gameini/conversations/Conv.ini");
    IniConfiguration* properties = configuration->GetConfiguration();
    int parsedLeft, parsedTop, parsedWidth, rectangleComponent, smallHeight;
    const char* value = properties->GetString("Rects", "SmallOuter");
    sscanf(value, "%d, %d, %d, %d", &rectangleComponent, &parsedTop, &parsedWidth, &smallHeight);
    smallOuter = Rect32(rectangleComponent, parsedTop,
        rectangleComponent + parsedWidth - 1, parsedTop + smallHeight - 1);
    value = properties->GetString("Rects", "SmallInner");
    sscanf(value, "%d, %d, %d, %d", &rectangleComponent, &parsedTop, &parsedWidth, &smallHeight);
    smallInner = Rect32(rectangleComponent, parsedTop,
        rectangleComponent + parsedWidth - 1, parsedTop + smallHeight - 1);
    value = properties->GetString("Rects", "LargeOuter");
    sscanf(value, "%d, %d, %d, %d", &parsedLeft, &parsedTop, &parsedWidth, &rectangleComponent);
    largeOuter.SetPositionAndSize(parsedLeft, parsedTop, parsedWidth, rectangleComponent);
    value = properties->GetString("Rects", "LargeInner");
    sscanf(value, "%d, %d, %d, %d", &parsedLeft, &parsedTop, &parsedWidth, &rectangleComponent);
    largeInner.SetPositionAndSize(parsedLeft, parsedTop, parsedWidth, rectangleComponent);
    value = properties->GetString("Rects", "Caption");
    sscanf(value, "%d, %d, %d, %d", &parsedLeft, &parsedTop, &parsedWidth, &rectangleComponent);
    captionRect.SetPositionAndSize(parsedLeft, parsedTop, parsedWidth, rectangleComponent);
    value = properties->GetString("Rects", "Image");
    sscanf(value, "%d, %d, %d, %d", &parsedLeft, &parsedTop, &parsedWidth, &rectangleComponent);
    imageRect.SetPositionAndSize(parsedLeft, parsedTop, parsedWidth, rectangleComponent);
    bodyFont = nullptr;
    captionFont = nullptr;
    value = properties->GetString("Fonts", "Caption");
    g_resourceManager->AcquireResource(FontResourceType, value, &captionFont, -1);
    value = properties->GetString("Fonts", "Body");
    g_resourceManager->AcquireResource(FontResourceType, value, &bodyFont, -1);
    Rect16 viewportBounds;
    g_mapViewport->GetBounds(&viewportBounds);
    int viewportWidth = static_cast<short>(viewportBounds.right - viewportBounds.left + 1);
    int viewportHeight = static_cast<short>(viewportBounds.bottom - viewportBounds.top + 1);
    int offsetX = static_cast<int>(static_cast<unsigned int>(
        viewportWidth - largeOuter.right + largeOuter.left - HorizontalPadding) *
        horizontalPlacement) / 2 + HorizontalMargin;
    int offsetY = static_cast<int>(static_cast<unsigned int>(
        viewportHeight - largeOuter.bottom + largeOuter.top - VerticalPadding) *
        verticalPlacement) / 2 + VerticalMargin;
    Rect16 windowBounds = {
        static_cast<short>(largeOuter.left + offsetX), static_cast<short>(largeOuter.top + offsetY),
        static_cast<short>(largeOuter.right + offsetX), static_cast<short>(largeOuter.bottom + offsetY)
    };
    CUIDialog::SetBounds(&windowBounds, 1, 0);
    ModifyFlags(0, ConversationClearedWindowFlag, 1);
    previousPhraseIndex = currentPhraseIndex = NoPhraseIndex;
    activeImage = smallImage;
    activeInner = smallInner;
    activeOuter = smallOuter;
    portrait = nullptr;
    savedViewLock = 0;
    finished = 0;
    defaultPortrait = nullptr;
    g_conversationWindows.push_back(this);
    delete configuration;
}

int ConversationWindow::InitializeConversation(const char* key)
{
    {
        stl::string filename;
        for (unsigned char loadFlags = LocalConversationLoadFlags;
            loadFlags <= GlobalConversationLoadFlags; ++loadFlags)
        {
            CVXConvRegistry* registry = loadFlags == LocalConversationLoadFlags
                ? g_localConversations : g_globalConversations;
            filename.assign(registry->GetConversationFilename(key));
            if (filename != kEmptyTextLiteral)
            {
                conversation.Load(filename.c_str(), loadFlags, nullptr, -1);
                break;
            }
        }
    }
    SelectCursor("default");
    actors.resize(actorNames.size(), nullptr);
    speakerPortraits.resize(actorNames.size(), nullptr);
    actorDescriptions.resize(actorNames.size(), stl::string());
    for (unsigned int index = 0; index < actorNames.size(); ++index)
    {
        CVXNamedObjQuery* query = g_namedObjectQueryRegistry->FindNamedQuery(actorNames[index]);
        if (!query)
        {
            continue;
        }
        query->Refresh();
        if (query->GetResults()->objectIds.size() == 1)
        {
            actors[index] = static_cast<CVXUnit*>(ResolveHandle(query->GetResults()->objectIds.front()));
        }
    }
    ResolvePhraseCandidates(&phraseCandidates, NoPhrase,
        conversation.xmlHandler.startupMode, conversation.xmlHandler.startupPhrases);
    if (phraseCandidates.size() == 1)
    {
        previousPhraseIndex = currentPhraseIndex;
        currentPhraseIndex = phraseCandidates.front();
        ExecutePhraseScripts(previousPhraseIndex, currentPhraseIndex);
        stl::string followUps = phrases[currentPhraseIndex].followUps;
        ResolvePhraseCandidates(&phraseCandidates, currentPhraseIndex,
            phrases[currentPhraseIndex].followUp, followUps);
    }
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    return InterfaceDialog::Initialize();
}

const char* ConversationWindow::SetActor(
    const char* name, CVXUnit* actor, const char* iconPath, const char* description)
{
    unsigned int actorIndex = 0;
    for (; actorIndex < conversation.xmlHandler.actors.size(); ++actorIndex)
    {
        if (conversation.xmlHandler.actors[actorIndex] == name)
            break;
    }
    if (actorIndex == conversation.xmlHandler.actors.size())
        return g_invalidCompressionArgumentError;

    actors[actorIndex] = actor;
    if (iconPath && *iconPath)
    {
        SharedBitmap* icon = AcquireSharedBitmap(iconPath, nullptr);
        if (!icon && GetLoggerInline()->reportInvalidThread)
        {
            LogFormatted(GetLoggerInline(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetLoggerInline(), "SetActor: Icon bitmap not found ('%s')!", iconPath);
        }
        speakerPortraits[actorIndex] = icon;
    }
    if (description && *description)
        actorDescriptions[actorIndex] = description;
    return nullptr;
}

int ConversationWindow::HasActor(CVXUnit* actor)
{
    for (unsigned int actorIndex = 0; actorIndex < conversation.xmlHandler.actors.size(); ++actorIndex)
    {
        if (actors[actorIndex] == actor)
            return 1;
    }
    return 0;
}

int ConversationWindow::FocusActors()
{
    savedViewBounds = g_mapView->viewport;
    int actorCount = 0;
    int sumX = 0;
    int sumY = 0;
    Point32 target;
    for (unsigned int actorIndex = 0; actorIndex < conversation.xmlHandler.actors.size(); ++actorIndex)
    {
        CVXUnit* actor = actors[actorIndex];
        if (!actor)
            continue;
        Point32* position = actor->GetTargetPosition(&target);
        sumX += position->x;
        sumY += position->y;
        ++actorCount;
    }

    int bindingBytes = g_zoomMap->OnMarkerNavigation();
    if (!actorCount)
        return bindingBytes;

    Point32 center(sumX / actorCount, sumY / actorCount);
    actorCenter = center;
    int terrainHeight = g_world->SampleHeight(&center);
    int screenY = (center.y * ConversationProjectionScale >> ConversationProjectionShift) - terrainHeight;
    int distanceX = center.x - (g_mapView->viewport.right + g_mapView->viewport.left) / 2;
    int distanceY = screenY - (g_mapView->viewport.bottom + g_mapView->viewport.top) / 2;
    unsigned int squaredDistance =
        static_cast<unsigned int>(distanceX) * distanceX + static_cast<unsigned int>(distanceY) * distanceY;
    if (IntegerSquareRoot(squaredDistance) > ConversationFocusDistance)
        g_mapView->CenterOn(center.x, screenY, 0);
    savedViewLock = g_viewLocked;
    g_viewLocked = 1;

    bindingBytes = 0;
    for (unsigned int actorIndex = 0; actorIndex < conversation.xmlHandler.actors.size(); ++actorIndex)
    {
        CVXUnit* actor = actors[actorIndex];
        if (actor)
        {
            if (actor->IsAnimationFinished())
            {
                Point32* position = actors[actorIndex]->GetTargetPosition(&target);
                if (actorCenter.x != position->x || actorCenter.y != position->y)
                    actors[actorIndex]->FacePoint(actorCenter);
            }
            actors[actorIndex]->RefreshVisibleObject();
        }
        bindingBytes = static_cast<int>(conversation.xmlHandler.actors.size() * sizeof(CVXUnit*));
    }
    return bindingBytes;
}

ConversationWindow::~ConversationWindow()
{
    g_conversationWindows.remove(this);
    g_resourceManager->ReleaseResource(kFontResourceType, &captionFont);
    g_resourceManager->ReleaseResource(kFontResourceType, &bodyFont);
    ReleaseSharedBitmap(smallImage);
    ReleaseSharedBitmap(largeImage);
    if (defaultPortrait)
    {
        ReleaseSharedBitmap(defaultPortrait);
    }
    for (unsigned int index = 0; index < GetActorNames().size(); ++index)
    {
        if (speakerPortraits[index])
        {
            ReleaseSharedBitmap(speakerPortraits[index]);
        }
    }
}

// Compiler gap: not proven equal to the original (VC6 passes no most-derived flag to the variadic ScriptInterpreter constructor 005f92d0, VC14 always does: different: 22 of 24 trials agree. First difference: call #2 to 005f92d0: stack argument 2 is 0x1001c400 in the original, 0x1 in the re). The game runs the original machine code for this function.
void ConversationWindow::AppendPhraseCandidate(stl::vector<unsigned int>* output, unsigned int phraseIndex,
    int previousPhraseIndex)
{
    if (IsPhraseConditionMet(*this, phraseIndex, previousPhraseIndex))
        output->push_back(phraseIndex);
    else
        output->push_back(phraseIndex | kFailedPhraseCondition);
}

void ConversationWindow::ResolvePhraseCandidates(stl::vector<unsigned int>* candidates, int phraseIndex,
    int selectionMode, stl::string names)
{
    candidates->clear();
    if (names.empty())
    {
        unsigned int index = static_cast<unsigned int>(phraseIndex) + 1;
        if (index >= GetPhrases().size())
        {
            return;
        }
        int speakerIndex = GetPhrases()[index].speakerIndex;
        for (; index < GetPhrases().size() && GetPhrases()[index].speakerIndex == speakerIndex; ++index)
        {
            AppendPhraseCandidate(candidates, index, phraseIndex);
        }
    }
    else
    {
        unsigned int offset = 0;
        do
        {
            unsigned int separator = names.find(';', offset);
            stl::string name = names.substr(offset, separator - offset);
            offset += name.size() + 1;
            for (unsigned int index = 0; index < GetPhrases().size(); ++index)
            {
                if (GetPhrases()[index].name == name)
                {
                    AppendPhraseCandidate(candidates, index, phraseIndex);
                }
            }
        } while (offset < names.size());
    }

    if (selectionMode == AllAvailablePhrases)
    {
        RemoveFailedPhraseCandidates(*candidates);
        return;
    }
    unsigned int selected = ~0u;
    if (selectionMode == RandomAvailablePhrase || selectionMode == FirstAvailablePhrase)
    {
        selected = SelectAvailablePhrase(*candidates, selectionMode == RandomAvailablePhrase);
    }
    else if (selectionMode != NoPhraseSelection)
    {
        int cursor = g_environment->GetInt(MakePhraseCursorKey(GetConversationName(), phraseIndex).c_str());
        int count = static_cast<int>(candidates->size());
        while (cursor < count && ((*candidates)[cursor] & kFailedPhraseCondition))
        {
            ++cursor;
        }
        if (cursor < count)
        {
            selected = (*candidates)[cursor++];
        }
        else if (selectionMode == CycleAvailablePhrases)
        {
            cursor = 0;
            while (cursor < count && ((*candidates)[cursor] & kFailedPhraseCondition))
            {
                ++cursor;
            }
            if (cursor < count)
            {
                selected = (*candidates)[cursor++];
            }
        }
        else if (selectionMode == SequentialThenFirstPhrase || selectionMode == SequentialThenRandomPhrase)
        {
            selected = SelectAvailablePhrase(*candidates, selectionMode == SequentialThenRandomPhrase);
        }
        g_environment->SetInt(MakePhraseCursorKey(GetConversationName(), phraseIndex).c_str(), cursor);
    }
    candidates->clear();
    if (static_cast<int>(selected) >= 0)
    {
        candidates->push_back(selected);
    }
}

void ConversationWindow::Draw(void* renderer, Rect16* clip)
{
    CDC* target = static_cast<CDC*>(renderer);
    CBitmap* frame = activeImage->GetBitmap();
    unsigned int color = frame->GetPixel(0, 0);
    activeImage->ForwardDrawToTarget(target, bounds[0], bounds[1],
        activeOuter.right - activeOuter.left + 1, activeOuter.bottom - activeOuter.top + 1,
        activeOuter.left, activeOuter.top, color, 0);

    int top = stl::max(activeInner.top + bounds[1], static_cast<int>(clip->top));
    int bottom = stl::min(activeInner.bottom + bounds[1], static_cast<int>(clip->bottom));
    int left = stl::max(activeInner.left + bounds[0], static_cast<int>(clip->left));
    int right = stl::min(activeInner.right + bounds[0], static_cast<int>(clip->right));
    CBitmap* surface = target->GetBackingBitmap();
    unsigned short* row = static_cast<unsigned short*>(surface->GetPixelAddress(left, top));
    surface = target->GetBackingBitmap();
    int stride = surface->pitch / 2;
    for (int y = top; y <= bottom; ++y)
    {
        for (int x = 0; x < right - left + 1; ++x)
        {
            row[x] = static_cast<unsigned short>((row[x] >> 1) & kHalfBrightnessMask);
        }
        row += stride;
    }
    if (portrait)
    {
        frame = portrait->GetBitmap();
        color = frame->GetPixel(0, 0);
        Rect32 imageBounds;
        const Rect32* sourceBounds = portrait->GetBounds(&imageBounds);
        Rect16 placement;
        placement.left = static_cast<short>(sourceBounds->left);
        placement.top = static_cast<short>(sourceBounds->top);
        placement.right = static_cast<short>(sourceBounds->right);
        placement.bottom = static_cast<short>(sourceBounds->bottom);
        Point32 center(
            (imageRect.left + bounds[0] + imageRect.right + bounds[0]) / 2,
            (imageRect.top + bounds[1] + imageRect.bottom + bounds[1]) / 2);
        placement.CenterOnPoint(&center);
        portrait->ForwardDrawToTarget(target, placement.left, placement.top,
            kPortraitCopyExtent, kPortraitCopyExtent, 0, 0, color, 0);
    }
    CUIDialog::Draw(renderer, clip);
}

void FreeConversationTextBuffer(CUIControl* control)
{
    delete[] static_cast<CUITextW*>(control)->textBuffer;
}

int ConversationWindow::AddPhraseText(Point16* position, unsigned int color, const ConversationPhrase* phrase,
    unsigned int controlId, int useChoiceText)
{
    Rect16 textBounds;
    textBounds.left = static_cast<short>(bounds[0] + position->x);
    textBounds.top = static_cast<short>(bounds[1] + position->y);
    textBounds.right = static_cast<short>(textBounds.left + activeInner.right - activeInner.left - kPhraseRightInset);
    textBounds.bottom = static_cast<short>(textBounds.top + kPhraseInitialHeight);

    CUITextW* control = new CUITextW(this, &textBounds, kPhraseTextStyle, controlId, 0);
    control->InitializeTextBuffer(new unsigned short[kPhraseTextCapacity], kPhraseTextCapacity, bodyFont, nullptr,
        kPhraseUndoBytes);
    control->UpdateOptionalTextSettings(&color, nullptr, nullptr);
    control->cleanupCallback = FreeConversationTextBuffer;
    control->textWidth = static_cast<short>(textBounds.right - textBounds.left + 1);

    bool showChoiceText = useChoiceText && phrase->choiceText != "";
    control->SetText(showChoiceText ? phrase->choiceText.c_str() : phrase->text.c_str(), 0);

    textBounds.bottom = static_cast<short>(textBounds.top + control->GetRowCount() * control->lineHeight);
    control->SetBounds(&textBounds, 1, 0);
    position->y = static_cast<short>(textBounds.bottom - bounds[1] + kPhraseSpacing);

    if (useChoiceText)
        return useChoiceText;

    const stl::string& speechSound = phrase->additionalText;
    g_soundManager->StopChannelsById(kSpeechChannel);
    if (speechSound.empty())
        return reinterpret_cast<int>(phrase);
    return reinterpret_cast<int>(
        g_soundManager->PlaySound(speechSound.c_str(), kSpeechPriority, kSpeechChannel, -1, -1, 0, kSpeechVolume));
}

// Compiler gap: not proven equal to the original (VC6 passes no most-derived flag to the variadic ScriptInterpreter constructor 005f92d0, VC14 always does: different: 15 of 18 trials agree. First difference: call #1 to 005f92d0: stack argument 2 is 0x1002a600 in the original, 0x1 in the re). The game runs the original machine code for this function.
void ConversationWindow::ExecutePhraseScripts(int previousPhrase, int phraseIndex)
{
    const unsigned short previousSpeaker = GetSpeakerHandle(*this, previousPhrase);
    const unsigned short speaker = GetSpeakerHandle(*this, phraseIndex);
    const ConversationPhrase& phrase = GetPhrases()[phraseIndex];

    if (phrase.actionScript != "")
    {
        unsigned int compiledSize = 0;
        const ScriptBytecodeHeader* compiled = CompileScriptWithParameterString(
            phrase.actionScript.c_str(), "void, Unit prev_actor, Unit actor", &compiledSize);
        if (compiled)
        {
            ScriptObjectArgument previousActor = {previousSpeaker, 0};
            ScriptObjectArgument actor = {speaker, 0};
            ScriptInterpreter script(compiled, previousActor, actor, 1);
            stl::string scriptContext = kDirectorySlashSuffix + GetConversationName() + kDirectorySlashSuffix;
                script.ReplaceText(scriptContext.c_str());
            script.Execute(kPhraseScriptInstructionLimit, nullptr, 0);
        }
        else
        {
            LogScriptCompileError("Action script for phrase '%s' did not compile!", phrase);
        }
    }

    if (GetPhrases()[phraseIndex].returnScript == "")
        return;
    unsigned int compiledSize = 0;
    const ScriptBytecodeHeader* compiled = CompileScriptWithParameterString(
        GetPhrases()[phraseIndex].returnScript.c_str(), "str OUT, Unit prev_actor, Unit actor", &compiledSize);
    if (!compiled)
    {
        LogScriptCompileError("Return script for phrase '%s' did not compile!", GetPhrases()[phraseIndex]);
        return;
    }
    ScriptObjectArgument previousActor = {previousSpeaker, 0};
    ScriptObjectArgument actor = {speaker, 0};
    ScriptInterpreter script(compiled, "", previousActor, actor, 1);
    stl::string scriptContext = kDirectorySlashSuffix + GetConversationName() + kDirectorySlashSuffix;
    script.ReplaceText(scriptContext.c_str());
    script.Execute(kPhraseScriptInstructionLimit, nullptr, 0);
    char returnValue[kReturnValueCapacity];
    script.DecodeFirstOutputParameter(reinterpret_cast<unsigned char*>(returnValue));
    g_environment->SetString((kDirectorySlashSuffix + GetConversationName() + "/Return Value").c_str(), returnValue);
}

// Compiler gap: not proven equal to the original (different: 186 of 188 trials agree. First difference: call #3: original calls 0070aa80, rebuilt calls 0070aa8b). The game runs the original machine code for this function.
void ConversationWindow::RebuildConversationControls()
{
    Point16 cursor(static_cast<short>(activeInner.left + PhraseLeftPadding),
        static_cast<short>(activeInner.top));
    hoveredChoice = nullptr;

    for (CWindow* child = lastChild; child;)
    {
        CWindow* previous = child->previousSibling;
        RemoveChild(child, 1);
        delete child;
        child = previous;
    }

    int phraseIndex = currentPhraseIndex;
    if (phraseIndex == NoPhrase)
    {
        if (phraseCandidates.empty())
        {
            FinishConversation();
            if (!g_logger)
            {
                g_logger = new Logger;
            }
            if (!g_logger->reportInvalidThread)
            {
                return;
            }
            if (!g_logger)
            {
                g_logger = new Logger;
            }
            LogFormatted(g_logger, "\r\n ");
            if (!g_logger)
            {
                g_logger = new Logger;
            }
            LogFormattedWithContinuationPrefix(g_logger, "Conversation had no initial phrases!");
            return;
        }
        phraseIndex = phraseCandidates.front();
    }

    int speakerIndex = ConversationElementAt(phrases, phraseIndex).speakerIndex;
    const stl::string& description = speakerIndex == NoPhrase
        ? defaultSpeakerText : ConversationElementAt(actorDescriptions, speakerIndex);
    stl::string speakerText(description.begin(), description.end());
    if (speakerText == kEmptyTextLiteral && speakerIndex != NoPhrase && ConversationElementAt(actors, speakerIndex))
    {
        speakerText = static_cast<const stl::string&>(ConversationElementAt(actors, speakerIndex)->GetDisplayName());
    }
    else if (g_localAdventureLocalization)
    {
        speakerText = static_cast<const stl::string&>(
            g_localAdventureLocalization->TranslateNoteText(speakerText, kEmptyTextLiteral));
    }

    Rect16 captionBounds = {
        static_cast<short>(captionRect.left + bounds[0]),
        static_cast<short>(captionRect.top + bounds[1]),
        static_cast<short>(captionRect.right + bounds[0]),
        static_cast<short>(captionRect.bottom + bounds[1])
    };
    CUITextW* caption = new CUITextW(this, &captionBounds, CaptionStyle, CaptionControlId, 0);
    caption->InitializeTextBuffer(new unsigned short[TextBufferCapacity], TextBufferCapacity,
        captionFont, nullptr, TextUndoBufferSize);
    unsigned int color = NormalTextColor;
    caption->UpdateOptionalTextSettings(&color, nullptr, nullptr);
    caption->cleanupCallback = FreeConversationTextBuffer;
    caption->SetText(speakerText.c_str(), 0);

    if (speakerIndex == NoPhrase)
    {
        portrait = defaultPortrait;
    }
    else
    {
        portrait = ConversationElementAt(speakerPortraits, speakerIndex);
        if (!portrait)
        {
            CVXUnit* actor = ConversationElementAt(actors, speakerIndex);
            if (actor)
            {
                portrait = actor->icon && actor->icon->portrait
                    ? actor->icon->portrait : actor->definition->sharedBitmap;
            }
        }
    }

    CVXMapObj* previousSpeaker = g_conversationSpeaker;
    g_conversationSpeaker = speakerIndex == NoPhrase ? nullptr : ConversationElementAt(actors, speakerIndex);
    if (previousSpeaker)
    {
        previousSpeaker->RefreshVisibleObject();
    }
    if (g_conversationSpeaker)
    {
        g_conversationSpeaker->RefreshVisibleObject();
    }

    Rect16 frameBounds = {
        static_cast<short>(captionRect.left + bounds[0]),
        static_cast<short>(captionRect.top + bounds[1]),
        static_cast<short>(captionRect.right + bounds[0]),
        static_cast<short>(captionRect.bottom + bounds[1])
    };
    new CUIControl(this, &frameBounds, CaptionFrameStyle, CaptionFrameId, 0, nullptr);

    if (currentPhraseIndex != NoPhrase)
    {
        AddPhraseText(&cursor, NormalTextColor, &ConversationElementAt(phrases, currentPhraseIndex),
            PhraseControlId, 0);
    }
    if (phraseCandidates.size() > 1)
    {
        for (stl::vector<unsigned int>::iterator candidate = phraseCandidates.begin();
            candidate != phraseCandidates.end(); ++candidate)
        {
            unsigned int choiceIndex = static_cast<unsigned int>(candidate - phraseCandidates.begin());
            AddPhraseText(&cursor, ChoiceTextColor, &ConversationElementAt(phrases, *candidate), choiceIndex, 1);
        }
    }
    if (activeInner.bottom < static_cast<int>(cursor.y) - PhraseBottomPadding)
    {
        activeImage = largeImage;
        activeInner = largeInner;
        activeOuter = largeOuter;
    }
    Invalidate(nullptr, 1);
    CUIDialog::Initialize();
}

int ConversationWindow::HandleEvent(void* event)
{
    if (static_cast<WindowEvent*>(event)->notificationCode == ConversationRefresh)
    {
        RebuildConversationControls();
        return 0;
    }
    return InterfaceDialog::HandleEvent(event);
}

void ConversationWindow::FinishConversation()
{
    g_soundManager->StopChannelsById(SpeechChannelId);
    finished = 1;
    {
        stl::string key = kDirectorySlashSuffix + conversationName + g_conversationFinishedSuffix;
        g_environment->SetInt(key.c_str(), 1);
    }
    CVXMapObj* previousSpeaker = g_conversationSpeaker;
    g_conversationSpeaker = nullptr;
    if (previousSpeaker)
    {
        previousSpeaker->RefreshVisibleObject();
    }
    if (pauseGame)
    {
        g_game->OnPlayerLeft(0);
    }
    g_viewLocked = savedViewLock;
    if (!inputWasEnabled)
    {
        g_userInput->SetInputEnabled(0, 1);
    }
    g_activeConversation = nullptr;
    for (unsigned int index = 0; index < actorNames.size(); ++index)
    {
        if (actors[index] && !actors[index]->IsAnimationFinished())
        {
            actors[index]->UpdateVisibleDirection();
            actors[index]->RefreshVisibleObject();
        }
    }
    if (restoreViewport)
    {
        g_mapView->SetViewport(savedViewBounds, 0);
    }
}

void ConversationWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (finished)
        return;

    if (message == PointerEnter)
    {
        if (phraseCandidates.size() != 1)
        {
            hoveredChoice = AsText(FindMatchingChild(argument));
            if (hoveredChoice && hoveredChoice->controlId >= PhraseControlId)
                hoveredChoice = nullptr;
            if (hoveredChoice)
                RecolorChoice(hoveredChoice, HoverTextColor);
        }
    }
    else if (message == PointerLeave && hoveredChoice)
    {
        RecolorChoice(hoveredChoice, ChoiceTextColor);
    }

    const Point16* point = reinterpret_cast<const Point16*>(argument);
    if (point->x >= activeInner.left + bounds[0] && point->x <= activeInner.right + bounds[0] &&
        point->y >= activeInner.top + bounds[1] && point->y <= activeInner.bottom + bounds[1])
    {
        if ((message == PrimaryClick || message == AlternateClick) && phraseCandidates.size() <= 1)
        {
            if (phraseCandidates.size() != 1)
            {
                FinishConversation();
                return;
            }
            EnterPhrase(*this, phraseCandidates.front());
            PostNotification(this, RebuildNotification, 0, 0, 0);
        }
        if (message == PrimaryClick && phraseCandidates.size() > 1)
        {
            CUITextW* choice = AsText(FindMatchingChild(argument));
            if (choice && choice->controlId < PhraseControlId)
            {
                EnterPhrase(*this, phraseCandidates[choice->controlId]);
                if (GetPhrases()[currentPhraseIndex].choiceText == kEmptyTextLiteral)
                {
                    if (phraseCandidates.size() != 1)
                    {
                        FinishConversation();
                        return;
                    }
                    EnterPhrase(*this, phraseCandidates.front());
                }
                PostNotification(this, RebuildNotification, 0, 0, 0);
            }
        }
    }
    CUIDialog::HandleInputMessage(message, argument);
}

void ConversationWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message != ConversationAdvanceMessage || static_cast<short>(key) != VK_SPACE)
    {
        return;
    }

    const unsigned int candidateCount = phraseCandidates.size();
    if (candidateCount > 1)
    {
        return;
    }

    if (candidateCount != 1)
    {
        FinishConversation();
        return;
    }

    previousPhraseIndex = currentPhraseIndex;
    currentPhraseIndex = phraseCandidates.front();
    ExecutePhraseScripts(previousPhraseIndex, currentPhraseIndex);

    ResolvePhraseCandidates(&phraseCandidates, currentPhraseIndex, phrases[currentPhraseIndex].followUp,
                            stl::string(phrases[currentPhraseIndex].followUps));
    PostNotification(this, ConversationRefreshNotification, 0, 0, 0);
}

