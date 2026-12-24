#pragma once
#include "platform/CRuntime.h"



#pragma pack(push, 2)
// Six unsigned-short calendar and clock components populated from local system time.
class LocalDateTime
{
public:
    void ReadLocalTime();

    unsigned short year;
    unsigned short month;
    unsigned short day;
    unsigned short hour;
    unsigned short minute;
    unsigned short second;
};
#pragma pack(pop)

void GetCurrentDate(unsigned short* year, unsigned short* month, unsigned short* day);
