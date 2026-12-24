#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CWindow;
class InterfaceDialog;
class Rect16;

#pragma pack(push, 2)
class CVXInterfaceWnd : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXInterfaceWnd();
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual void DrawChildren(void* renderContext, void* clip);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual void SetControlsDisabled(int disabled);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXInterfaceWnd(CWindow* parentWindow, const char* optionalFile);
    void Show();
    void StartFadeOut();
    int IsInputIdle();
    CVXInterfaceWnd(unsigned int parentWindow, unsigned int optionalFile) : CVXInterfaceWnd(reinterpret_cast<CWindow*>(parentWindow), reinterpret_cast<const char*>(optionalFile))
    {
    }

    int initiallyVisible;
    int fadeActive;
    unsigned int updateInterval;
    unsigned int fadeLevel;
    unsigned int fadeStartLevel;
    unsigned int showStartTime;
    int lastFadeFrame;
    unsigned int lastInputTime;
};
#pragma pack(pop)

void __fastcall DestroyInterfaceWindowSubobject(InterfaceDialog* window);
void InitializeInterfaceWindowRegistry();
void DestroyInterfaceWindowRegistry();
void ClearRegisteredWindowFlag();
void SetRegisteredWindowFlag();
void DestroyRegisteredInterfaceWindows();
void __stdcall RefreshActiveObjectHelp(void* object);

extern const char* g_cvxInterfaceWndClassName;
extern unsigned char g_interfaceWindowRegistryDestroyed;
extern stl::list<InterfaceDialog*> g_registeredInterfaceWindows;
