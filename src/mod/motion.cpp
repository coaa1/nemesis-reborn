// Smoother motion. The game moved a walking unit's picture at most every 150 ms (flying units every 40 ms), so on a modern
// monitor everything that moved stuttered at about 7 steps a second. The engine already splits a move into such steps itself
// (CVXVisibleEntity::UpdateAnimation reschedules a moving picture after at most maxAnimationUpdateInterval), so the step is
// now shorter than one refresh of the monitor. Only the picture moves more often: the unit's own position, its frames and when
// its animation ends are the same as before, so games, saves and replays are unchanged.
//
// Vegetation: trees, bushes and other decor sway one animation at a time, but the game let only 12 of them do so on the whole
// map at once. Now as many as 127 can.
#include "motion.h"

typedef unsigned char byte;

extern "C" {
__declspec(dllimport) void* __stdcall GetModuleHandleA(const char* name);
__declspec(dllimport) void* __stdcall GetProcAddress(void* module, const char* name);
}

namespace {

const unsigned long kExecuteReadWrite = 0x40;

// The game imports neither, so they are looked up in kernel32.
typedef int(__stdcall* VirtualProtectFunction)(void* address, unsigned long size, unsigned long protect, unsigned long* old);
typedef int(__stdcall* FlushInstructionCacheFunction)(void* process, const void* address, unsigned long size);
void* const kCurrentProcess = reinterpret_cast<void*>(-1);

// Game milliseconds between steps of a moving picture: 125 steps a second at normal game speed, more than a 120 Hz monitor shows.
const unsigned int kPictureStepInterval = 8;
const byte kMostSwayingDecor = 127;                         // the largest an 8-bit comparison allows

// Writes `size` bytes at `address`, if the bytes there are still `expected` (a game that is not the one we know stays as it was).
bool patch(unsigned int address, const void* expected, const void* replacement, unsigned int size)
{
    byte* code = reinterpret_cast<byte*>(address);
    for (unsigned int i = 0; i < size; ++i)
        if (code[i] != static_cast<const byte*>(expected)[i])
            return false;
    void* kernel = GetModuleHandleA("kernel32.dll");
    VirtualProtectFunction protect = reinterpret_cast<VirtualProtectFunction>(GetProcAddress(kernel, "VirtualProtect"));
    FlushInstructionCacheFunction flush =
        reinterpret_cast<FlushInstructionCacheFunction>(GetProcAddress(kernel, "FlushInstructionCache"));
    unsigned long previous;
    if (!protect || !protect(code, size, kExecuteReadWrite, &previous))
        return false;
    for (unsigned int i = 0; i < size; ++i)
        code[i] = static_cast<const byte*>(replacement)[i];
    protect(code, size, previous, &previous);
    if (flush)
        flush(kCurrentProcess, code, size);
    return true;
}

bool patchWord(unsigned int address, unsigned int expected, unsigned int replacement)
{
    return patch(address, &expected, &replacement, sizeof expected);
}

}  // namespace

void motion::start()
{
    // CVXVisibleEntity::CVXVisibleEntity: maxAnimationUpdateInterval = 150 (mov dword ptr [esi+84h], 150)
    patchWord(0x00481c15, 150, kPictureStepInterval);
    // CVXFlyingUnit::UpdateVisibleObject: entity->maxAnimationUpdateInterval = 40 (mov dword ptr [edx+84h], 40)
    patchWord(0x004e11e4, 40, kPictureStepInterval);
    // CVXVisibleDecorObj::CycleScheduledAnimation: g_activeDecorAnimationCount < 12 (cmp dword ptr [7ca6b0h], 0Ch)
    const byte twelve = 12;
    patch(0x00481a04, &twelve, &kMostSwayingDecor, 1);
}
