#pragma once
#include "stl/string.h"
#include "game/ScriptEnvironment.h"

struct LaunchOptions;

#pragma pack(push, 2)
// Launch mode, player name, networking mode, sixteen IPv4 addresses, and count.
struct LaunchOptions
{
    LaunchOptions() : launchMode(2), networkMode(2), addressCount(0)
    {
        playerName = kEmptyTextLiteral;
    }

    int launchMode;
    stl::string playerName;
    int networkMode;
    unsigned int ipAddresses[16];
    int addressCount;
};
#pragma pack(pop)

int CheckForExistingInstance();
void RestoreTerminalWindow();
void RegisterGameScriptBindings();
bool ClearLaunchOptionByte(unsigned char* target);
LaunchOptions* ParseLaunchOptions(const char* commandLine);

extern unsigned int g_savedApplicationSecondArgument;
extern unsigned int g_savedApplicationFourthArgument;
extern void* g_instanceMutex;
