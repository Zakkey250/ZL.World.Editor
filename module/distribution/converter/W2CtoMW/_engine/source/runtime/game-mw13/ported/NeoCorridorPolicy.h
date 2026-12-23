#pragma once
// Map lines are directional references; wide roads and wall-embedded lines
// need room for the actual supported lane. Topology/CP windows and complete
// static body sweeps remain authoritative; this never permits wall crossing.
// Reserve body/turning clearance around the adaptive lattice's 42 m maximum
// offset. The progress projector's separate
// 65 m eligibility limit is not enlarged.
constexpr float NeoRouteTolerance=48.f;
constexpr float NeoLaneExtent=42.f;
