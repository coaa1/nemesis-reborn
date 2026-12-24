// Windows, without the macros that take names the game uses itself.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <imagehlp.h>

#undef CopyFile
#undef CopyMemory
#undef CreateDesktop
#undef DeleteFile
#undef DrawText
#undef FillMemory
#undef GetClassName
#undef LoadImage
#undef LoadMenu
#undef MoveMemory
#undef PlaySound
#undef RemoveDirectory
#undef SearchPath
#undef SendMessage
