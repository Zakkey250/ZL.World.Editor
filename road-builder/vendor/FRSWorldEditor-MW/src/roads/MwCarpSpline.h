#pragma once
#include "nfs/MwCarpEdits.h"
#include "roads/RoadNetwork.h"

namespace roads {
// Atomic update; native geometry and lane profiles remain game data. Binding
// metadata stays in the editor project and never enters the game's CARP.
bool SyncMwCarpSplines(const Network& network, const nfs::MwRoadGraph& graph,
                      nfs::MwCarpEdits& edits, bool create, std::wstring& error);
}
