#include "world/RandomMapSettings.h"

#include "resource/PersistStream.h"

#include "stl/algorithm.h"

RandomMapSettings* RandomMapSettings::CopyOptionsFrom(const RandomMapSettings* source)
{
    randomMapXml = source->randomMapXml;
    mapSize = source->mapSize;
    stl::copy(source->teams, source->teams + sizeof(teams), teams);
    stl::copy(source->races, source->races + sizeof(races), races);
    noDecorations = source->noDecorations;
    noItemHolders = source->noItemHolders;
    noOutposts = source->noOutposts;
    noRuins = source->noRuins;
    noShipyards = source->noShipyards;
    noStonehenge = source->noStonehenge;
    noStrongholds = source->noStrongholds;
    noTeleports = source->noTeleports;
    noTeutonTents = source->noTeutonTents;
    noTrees = source->noTrees;
    noVillages = source->noVillages;
    noWildlife = source->noWildlife;
    return this;
}

RandomMapSettings::RandomMapSettings()
    : mapSize(0),
      teams(),
      races(),
      noDecorations(0),
      noItemHolders(0),
      noOutposts(0),
      noRuins(0),
      noShipyards(0),
      noStonehenge(0),
      noStrongholds(0),
      noTeleports(0),
      noTeutonTents(0),
      noTrees(0),
      noVillages(0),
      noWildlife(0)
{
}

void RandomMapSettings::Persist(CVXPersistStream* stream)
{
    stream->SerializeString(&randomMapXml, "randommapXML");
    stream->SerializeLong(&mapSize, "mapsize");
    stream->SerializeBytes(teams, sizeof(teams), "teams");
    stream->SerializeBytes(races, sizeof(races), "race");
    stream->SerializeUnsignedInt(&noDecorations, "no_decorations");
    stream->SerializeUnsignedInt(&noItemHolders, "no_itemholders");
    stream->SerializeUnsignedInt(&noOutposts, "no_outposts");
    stream->SerializeUnsignedInt(&noRuins, "no_ruins");
    stream->SerializeUnsignedInt(&noShipyards, "no_shipyards");
    stream->SerializeUnsignedInt(&noStonehenge, "no_stonehenge");
    stream->SerializeUnsignedInt(&noStrongholds, "no_strongholds");
    stream->SerializeUnsignedInt(&noTeleports, "no_teleports");
    stream->SerializeUnsignedInt(&noTeutonTents, "no_teutontents");
    stream->SerializeUnsignedInt(&noTrees, "no_trees");
    stream->SerializeUnsignedInt(&noVillages, "no_villages");
    stream->SerializeUnsignedInt(&noWildlife, "no_wildlife");
}
