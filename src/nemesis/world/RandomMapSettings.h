#pragma once
#include "stl/string.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;

#pragma pack(push, 2)
class RandomMapSettings : public CVXPersistent
{
public:
    virtual ~RandomMapSettings()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    RandomMapSettings* CopyOptionsFrom(const RandomMapSettings* source);
    RandomMapSettings();

    stl::string randomMapXml;
    int mapSize;
    unsigned char teams[8];
    unsigned char races[8];
    unsigned int noDecorations;
    unsigned int noItemHolders;
    unsigned int noOutposts;
    unsigned int noRuins;
    unsigned int noShipyards;
    unsigned int noStonehenge;
    unsigned int noStrongholds;
    unsigned int noTeleports;
    unsigned int noTeutonTents;
    unsigned int noTrees;
    unsigned int noVillages;
    unsigned int noWildlife;
};
#pragma pack(pop)
