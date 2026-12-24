#pragma once
#include "base/Object.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CWindow;

#pragma pack(push, 2)
class CVXUIConfirm : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXUIConfirm();
    virtual int HandleEvent(void* event);
    virtual void LoadMenu();
    virtual unsigned int ShowConfirmation(const char* text, CWindow* notificationTarget);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIConfirm(unsigned int context);

    unsigned int notificationTarget;
    unsigned int notificationContext;
};
#pragma pack(pop)

extern const char* g_cVXUIConfirmClassName;
