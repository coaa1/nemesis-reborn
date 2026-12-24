#pragma once
#include "ui/Dialog.h"

class StatisticsWindow;

#pragma pack(push, 2)
class StatisticsWindow : public InterfaceDialog
{
public:
    virtual ~StatisticsWindow();
    virtual int HandleEvent(void* event);
    void UpdateGameTimeText();
    void UpdateStatisticCell(int row, int column, int value, int total);
    void ShowGoldProduction();
    void ShowScores();
    void ShowUnitStatistics();
    void ShowResourceStatistics();
    StatisticsWindow();

    int playerCount;
    int playerIds[8];
};
#pragma pack(pop)

void ShowStatisticsWindow();
void DestroyStatisticsWindow();

extern const char* g_cUIBkgndClassName;
extern const unsigned int kAmountTextColorsByCompletion[2];
extern StatisticsWindow* g_statisticsWindow;
