#pragma once



#pragma pack(push, 2)
class CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
};
#pragma pack(pop)

void ReturnWithoutAction();

extern const char* g_cObjectClassName;
