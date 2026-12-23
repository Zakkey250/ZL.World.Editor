#pragma once

struct PublicRefillSite {
    Vec3 position;
    bool city;
};

static std::vector<EventIcon> publicCityIcons;
static std::vector<PublicRefillSite> publicRefillSites;

static void LoadPublicMapSites() {
    using namespace w2v2disk;
    const auto path = std::filesystem::path(root) / "W2CMWPublic" / "map-sites.json";
    try {
        const auto* packed = triCityBayStore
            ? triCityBayStore->bundle().find(51, "environment/map-sites") : nullptr;
        B bytes;
        if (packed) {
            need(packed->bytes <= 32768, "packed map sites size");
            bytes = triCityBayStore->bundle().read(*packed);
        } else {
            if (!std::filesystem::exists(path)) return;
            File file(path);
            bytes = file.read(0, file.size, 32768);
        }
        const auto doc = parse(bytes, 32768);
        need(doc.at("schema") == 1, "map site schema");
        if (!packed) need(doc.at("generation") == v2Store.buildId, "map site generation");
        const bool matchingCity = packed ||
            (triCityBayStore && doc.at("cityBuildId") == triCityBayStore->buildId);
        const auto position = [](const J& value) {
            vec(value, 3);
            const Vec3 p{float(number(value[0])), float(number(value[1])), float(number(value[2]))};
            need(std::abs(p.x) < 25000.f && std::abs(p.y) < 25000.f && std::abs(p.z) < 1500.f,
                 "map site bounds");
            return p;
        };
        const auto& icons = doc.at("cityIcons");
        const auto& refill = doc.at("refills");
        need(icons.is_array() && icons.size() <= 80 && refill.is_array() && refill.size() <= 48,
             "map site count");
        std::vector<EventIcon> verifiedIcons;
        std::vector<const TriCityFacility*> verifiedFacilities;
        std::vector<PublicRefillSite> verifiedRefills;
        for (const auto& row : icons) {
            const auto type = uintv(row.at("type"));
            need(type >= 8 && type <= 11, "map site icon kind");
            if (!matchingCity) continue;
            auto site = position(row.at("position"));
            if (type != 11) {
                if (const auto* facility = FindTriCityFacility(type, site)) {
                    need(std::find(verifiedFacilities.begin(), verifiedFacilities.end(), facility) ==
                         verifiedFacilities.end(), "duplicate city facility");
                    verifiedFacilities.push_back(facility);
                    site = facility->ring;
                }
            }
            verifiedIcons.push_back({static_cast<unsigned short>(type), 3, -1, -1,
                nullptr, nullptr, site, 0, 0});
        }
        for (const auto& row : refill) {
            const auto& region = row.at("region");
            need(region == "Palmont" || region == "Tri-City Bay", "refill site region");
            const bool city = region == "Tri-City Bay";
            if (city && !matchingCity) continue;
            verifiedRefills.push_back({position(row.at("position")), city});
        }
        publicCityIcons.swap(verifiedIcons);
        publicCityFacilities.swap(verifiedFacilities);
        publicRefillSites.swap(verifiedRefills);
        if (worldLogEnabled)
            Log("PUBLIC_MAP_SITES_ACTIVE icons=%u refill=%u city=%u facilities=%u",
                unsigned(publicCityIcons.size()), unsigned(publicRefillSites.size()), unsigned(matchingCity),
                unsigned(publicCityFacilities.size()));
    } catch (const std::exception& error) {
        if (worldLogEnabled) Log("PUBLIC_MAP_SITES_REFUSED reason=%s", error.what());
    }
}

static bool PublicSiteVisible(const EventIcon& marker, const BYTE* manager, bool roaming, bool city) {
    return marker.type == 11 ? manager[0x2C9] != 0
                             : roaming && manager[city || marker.type == 8 ? 0x2CF : 0x2CB] != 0;
}

static void ReleasePublicCityRings() {
    for (auto& marker : publicCityIcons)
        if (marker.model || marker.emitter || (marker.flags & 4))
            reinterpret_cast<void(__thiscall*)(void*)>(0x5E5A00)(&marker);
}

static void TickPublicCityRings(const BYTE* manager, bool roaming) {
    // Gameplay effects are destroyed during the menu's world transition.
    // Release the privately owned rings before entering it and recreate them
    // only once the native return pose has been consumed in free roam.
    if (palmont_facility::returnFacility >= 0) return;
    for (auto& marker : publicCityIcons) {
        const auto delta = Sub(marker.position, cameraPosition);
        const bool visible = Dot(delta, delta) < 220.f * 220.f &&
                             PublicSiteVisible(marker, manager, roaming, true);
        if (!visible) {
            if (marker.model || marker.emitter || (marker.flags & 4))
                reinterpret_cast<void(__thiscall*)(void*)>(0x5E5A00)(&marker);
            continue;
        }
        const auto* info = reinterpret_cast<const unsigned*>(0x8F5A58) + 3 * marker.type;
        marker.flags |= 3;
        if (!(marker.flags & 4) || (info[1] && !marker.model) || (info[2] && !marker.emitter)) {
            const auto beforeModel = marker.model, beforeEmitter = marker.emitter;
            reinterpret_cast<void(__thiscall*)(void*)>(0x5EC270)(&marker);
            if (beforeModel != marker.model || beforeEmitter != marker.emitter)
                marker.flags &= ~8u;
        }
        if (!(marker.flags & 8)) reinterpret_cast<void(__thiscall*)(void*)>(0x5E5BB0)(&marker);
    }
}

extern "C" __declspec(dllexport) const char* __cdecl W2MW_FindArsenalRefillV1(float x, float y, float z) {
    if (!W2MW_IsWorldActiveV1() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return nullptr;
    float nearest = 20.f * 20.f;
    const PublicRefillSite* match = nullptr;
    for (const auto& site : publicRefillSites) {
        const float dx = x - site.position.x, dy = y - site.position.y;
        const float horizontalSquared = dx * dx + dy * dy;
        if (horizontalSquared >= nearest || std::abs(z - site.position.z) > 5.f) continue;
        nearest = horizontalSquared;
        match = &site;
    }
    return match ? (match->city ? "Tri-City Bay" : "Palmont") : nullptr;
}
