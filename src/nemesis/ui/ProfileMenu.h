#pragma once
#include "stl/string.h"
#include "base/Object.h"
#include "game/PlayerProfile.h"
#include "ui/Menu.h"
#include "ui/Window.h"

class CUISList;
class CUITextW;
class CWindow;
class PlayerProfile;
class ProfileManager;

#pragma pack(push, 2)
class CVXUIProfile : public CVXUIMenu, virtual public CObject
{
public:
    virtual ~CVXUIProfile();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void PopulateProfileList();
    void RefreshSelectedProfile();
    CVXUIProfile();
    void BeginProfileNameEdit();
    bool EndProfileNameEdit(char* buffer);
    bool CommitProfileNameEdit();

    ProfileManager* profileManager;
    CWindow* previousFocusWindow;
    int selectedProfileIndex;
};
#pragma pack(pop)

void InitializeProfileStatisticLabelKeys();
void DestroyProfileStatisticLabelKeys();
void InitializeProfileStatisticLabels();
void DestroyProfileStatisticLabels();
void LocalizeProfileStatisticLabels();
void FreeProfileStatisticRowBuffers();
void PopulateProfileStatistics(CUISList* list, CUITextW* titleControl, PlayerProfile* profile);

extern const char* g_cUISListClassName;
extern const char* g_cVXUIProfileClassName;
extern const unsigned short kProfileTextControlWordSequence[4];
extern const char g_profileMultiplayerGamesLabelText[18];
extern const char g_profileSinglePlayerGamesLabelText[20];
extern const char g_profileRankLabelText[5];
extern const char g_profileStatisticTranslationSuffix[9];
extern stl::string g_profileStatisticLabelKeys[14];
extern stl::string g_profileEarlierWinRateLabelKey;
extern stl::string g_profileLaterWinRateLabelKey;
extern stl::string g_profileGameTimeLabelKey;
extern stl::string g_profileLunchLabelKey;
extern stl::string g_profileFavoriteNationLabelKey;
extern stl::string g_profileFavoriteUnitLabelKey;
extern stl::string g_profileResourcesSpentLabelKey;
extern stl::string g_profileDinnerLabelKey;
extern stl::string g_profileUnitsEliminatedLabelKey;
extern stl::string g_profileUnitsLostLabelKey;
extern stl::string g_profileRitualHealthSpentLabelKey;
extern stl::string g_profileMostExperiencedUnitLabelKey;
extern stl::string g_profileMaximumUnitCountLabelKey;
extern char* g_profileStatisticRowBuffers[14];
extern char* g_profileEarlierWinRateRowBuffer;
extern char* g_profileLaterWinRateRowBuffer;
extern char* g_profileElapsedHoursRowBuffer;
extern char* g_profileFavoriteNationRowBuffer;
extern char* g_profileFavoriteUnitRowBuffer;
extern char* g_profileResourcesSpentRowBuffer;
extern char* g_profileUnitsEliminatedRowBuffer;
extern char* g_profileUnitsLostRowBuffer;
extern char* g_profileRitualHealthSpentRowBuffer;
extern char* g_profileMostExperiencedUnitRowBuffer;
extern char* g_profileMaximumUnitCountRowBuffer;
extern stl::string g_profileStatisticLabels[14];
extern stl::string g_profileEarlierWinRateCaption;
extern stl::string g_profileLaterWinRateCaption;
extern stl::string g_profileGameTimeCaption;
extern stl::string g_profileFavoriteNationCaption;
extern stl::string g_profileFavoriteUnitCaption;
extern stl::string g_profileResourcesSpentCaption;
extern stl::string g_profileUnitsEliminatedCaption;
extern stl::string g_profileUnitsLostCaption;
extern stl::string g_profileRitualHealthSpentCaption;
extern stl::string g_profileMostExperiencedUnitCaption;
extern stl::string g_profileMaximumUnitCountCaption;
