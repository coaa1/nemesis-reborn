#include "platform/LocalDateTime.h"

#include "platform/CRuntime.h"
#include "platform/Win32.h"

struct tm
{
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
};

void GetCurrentDate(unsigned short* year, unsigned short* month, unsigned short* day)
{
    tm localTime;
    _getsystime(&localTime);
    *year = static_cast<unsigned short>(localTime.tm_year);
    *month = static_cast<unsigned short>(localTime.tm_mon + 1);
    *day = static_cast<unsigned short>(localTime.tm_mday);
}

void LocalDateTime::ReadLocalTime()
{
    SYSTEMTIME localTime;
    GetLocalTime(&localTime);
    year = localTime.wYear;
    month = localTime.wMonth;
    day = localTime.wDay;
    hour = localTime.wHour;
    minute = localTime.wMinute;
    second = localTime.wSecond;
}
