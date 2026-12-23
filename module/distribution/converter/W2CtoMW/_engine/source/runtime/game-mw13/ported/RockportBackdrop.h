#pragma once

// These draws are the World United proxies that overlap authored detail in
// Rockport. Keep the classification shared by the scene and shadow passes.
static bool RockportHillsideProxy(unsigned section, unsigned texture) {
    return worldUnitedRockportHillsideLod && section == 28069 &&
        (texture == 0xECF98A90u || texture == 0xE7C4C3E4u || texture == 0xFF561F93u ||
         texture == 0xB9A162C6u);
}

static bool RockportImportedHillside(unsigned section, unsigned ordinal, unsigned texture) {
    if (!worldUnitedRockportHillsideLod) return false;
    // Section 3424 contains the detached fir skyline cards above the local ridge.
    const bool firSkyline = section == 3424 && (texture == 0x1E11B4F0u || texture == 0x1E11C12Bu);
    const bool hillside = section == 1907 && texture == 0xECF98A90u &&
        ordinal >= 1551 && ordinal <= 1567;
    return firSkyline || hillside;
}

static bool RockportBackdropVisible(unsigned section, unsigned ordinal, unsigned texture,
                                     Vec3 eye, unsigned viewerZone, float distanceSquared) {
    if (!worldUnitedRockportHillsideLod) return true;
    const bool palmont = viewerZone >= 1000 && viewerZone < 2000;
    if (palmont && ((section == 1851 && texture == 0xFF561F93u) ||
        (section == 28068 && texture == 0x948D1AF7u))) return false;
    if (RockportImportedHillside(section, ordinal, texture)) {
        return distanceSquared >= 650.f * 650.f;
    }
    if (!RockportHillsideProxy(section, texture)) return true;
    if (palmont || distanceSquared < 650.f * 650.f) return false;

    const auto outsideRoad = [&](float x, float y) {
        const float dx = eye.x - x, dy = eye.y - y;
        return dx * dx + dy * dy > 275.f * 275.f;
    };
    return outsideRoad(-520.f, 2509.f) && outsideRoad(-24.f, 3669.f);
}

static bool BackdropShadowsUseDraws(unsigned section) {
    return worldUnitedHiddenDraws.count(section) || (worldUnitedRockportHillsideLod &&
        (section == 1851 || section == 1907 || section == 3424 ||
         section == 28068 || section == 28069));
}
