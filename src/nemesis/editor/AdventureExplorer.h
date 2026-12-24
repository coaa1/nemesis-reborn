#pragma once

class CBrowser;
class CUIAdvExplorerDlg;

void PopulateAdventureExplorer(CBrowser* browser, int useCurrentMap);
CUIAdvExplorerDlg* CreateAdventureExplorerDialog(int x, int y, const char* configuration, int kind);
CUIAdvExplorerDlg* OpenAdventureExplorer(int x, int y);
void AdventureExplorerPositionExitCallback();
void ShowAdventureExplorerEntry(const char* path);
void DestroyExplorerWindow();

extern unsigned char g_adventureExplorerPositionInitializationFlags;
extern CBrowser* g_lastAdventureExplorerTreeIdentifier;
extern int g_nextAdventureExplorerX;
extern int g_nextAdventureExplorerY;
