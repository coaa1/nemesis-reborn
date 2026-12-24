#include "game/PlayerSetup.h"

#include "stl/algorithm.h"

namespace
{
const int kUnassignedColor = -1;
const int kDefaultNation = 4;
}

PlayerSetupRecord::PlayerSetupRecord(const PlayerSetupRecord& source)
    : text(source.text)
{
    stl::copy(source.scalarValues, source.scalarValues + 6, scalarValues);
}

PlayerSetupRecord* PlayerSetupRecord::Assign(const PlayerSetupRecord* source)
{
    text = source->text;
    stl::copy(source->scalarValues, source->scalarValues + 6, scalarValues);
    return this;
}

PlayerSetupEntry::PlayerSetupEntry()
    : type(0), color(kUnassignedColor), ready(0), nation(kDefaultNation), team(0), bonus(0)
{
}
