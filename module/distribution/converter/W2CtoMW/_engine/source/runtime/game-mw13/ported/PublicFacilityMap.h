#pragma once

namespace public_facility_map {
using Object = unsigned*;
using BuildCategory = void(__thiscall*)(void*, unsigned);
using UpdateRadar = void(__thiscall*)(void*, void*);
static BuildCategory originalCategory = nullptr;
static UpdateRadar originalRadar = nullptr;
static constexpr unsigned facilitySlots = 32;
static constexpr unsigned nativeRadarSlots = 8;
static constexpr unsigned firstFacility = 8;
static constexpr unsigned lastFacility = 10;
static constexpr unsigned hidingSpot = 11;
static constexpr unsigned radarTypes = hidingSpot - firstFacility + 1;
struct RadarCollection {
    void* player;
    EventIcon* icons[200];
    int count = 0;
    bool wrapped = false;
};
static thread_local RadarCollection* radarCollection = nullptr;

static Object Find(Object package, unsigned hash) {
    return reinterpret_cast<Object(__thiscall*)(void*, unsigned)>(0x5B8550)(package, hash);
}

// FEng packages own their object lists. Append to the same list as the
// installed map's native icon so its layer, group and lifetime are inherited.
static unsigned* ParentList(unsigned* list, Object target, unsigned depth = 0) {
    if (depth > 12 || list[0] > 4096) return nullptr;
    auto object = reinterpret_cast<Object>(list[1]);
    for (unsigned i = 0; object && i < list[0]; ++i, object = reinterpret_cast<Object>(object[1])) {
        if (object == target) return list;
        if (object[6] == 5)
            if (auto* parent = ParentList(object + 24, target, depth + 1)) return parent;
    }
    return nullptr;
}

static Object AddTemplate(Object package, unsigned* list, Object model, unsigned hash) {
    const auto clone = (*reinterpret_cast<Object(__thiscall**)(Object, bool)>(*model + 4))(model, false);
    if (!clone) return nullptr;
    clone[4] = hash;
    clone[22] = 0;
    const unsigned dataSize = model[12];
    if (model[11] && clone[11] && dataSize == clone[12] && dataSize >= 0x40 && dataSize <= 256)
        memcpy(reinterpret_cast<void*>(clone[11]), reinterpret_cast<void*>(model[11]), dataSize);
    auto tail = reinterpret_cast<Object>(list[2]);
    clone[1] = 0;
    clone[2] = unsigned(tail);
    if (tail) tail[1] = unsigned(clone);
    else list[1] = unsigned(clone);
    list[2] = unsigned(clone);
    ++list[0];
    unsigned connector[] = {0x8A2CD0, unsigned(package), unsigned(package + 26)};
    reinterpret_cast<bool(__thiscall*)(void*, void*)>(0x5BC670)(connector, clone);
    // These are image objects in the same package and can share the
    // template's borrowed texture handle and render context.
    clone[8] = model[8];
    clone[9] = model[9];
    reinterpret_cast<void(__cdecl*)(void*)>(0x514C70)(clone);
    return clone;
}

static Object Package(void* screen) {
    auto engine = *reinterpret_cast<void**>(0x91CADC);
    auto name = *reinterpret_cast<const char**>(static_cast<BYTE*>(screen) + 0x10);
    return engine && name ? reinterpret_cast<Object(__thiscall*)(void*, const char*)>(0x516AF0)(engine, name)
                          : nullptr;
}

static void EnsureTemplates(Object package, unsigned type, unsigned count) {
    const auto format = reinterpret_cast<const char* const*>(0x8F3AC0)[type * 5];
    const auto key = [format](unsigned index) {
        return reinterpret_cast<unsigned(__cdecl*)(const char*, ...)>(0x573140)(format, index);
    };
    const auto model = Find(package, key(0));
    if (!model || model[6] != 1) return;
    auto* list = ParentList(package + 18, model);
    if (!list) return;
    unsigned added = 0;
    for (unsigned index = 1; index < std::min(count, facilitySlots); ++index) {
        const auto hash = key(index);
        if (Find(package, hash)) continue;
        if (!AddTemplate(package, list, model, hash)) break;
        ++added;
    }
    if (worldLogEnabled)
        Log("PUBLIC_FACILITY_WORLD_MAP type=%u requested=%u extra_templates=%u", type, count, added);
}

static int ListIcons(EventIcon** icons, void* player) {
    const auto* manager = palmont_facility::Manager();
    return manager ? reinterpret_cast<int(__thiscall*)(const void*, EventIcon**, void*)>(0x5E4940)(
        manager, icons, player) : 0;
}

static bool Active() {
    return loaderActive && !propNativeReference && eventBridgeActive;
}

static bool SharedPalmontEntrance(const EventIcon& icon) {
    return std::any_of(std::begin(palmontFacilities), std::end(palmontFacilities), [&icon](const auto& site) {
        if (!site.shared) return false;
        const Vec3 position{site.position.z, -site.position.x, site.position.y};
        const auto delta = Sub(icon.position, position);
        return delta.x * delta.x + delta.y * delta.y < 12.f * 12.f;
    });
}

static void __fastcall Category(void* map, void*, unsigned type) {
    if (type < firstFacility || type > lastFacility || !Active()) return originalCategory(map, type);
    if (auto package = Package(map)) {
        EventIcon* icons[200];
        const int count = ListIcons(icons, palmont_facility::LocalPlayer());
        unsigned matching = 0;
        for (int i = 0; i < count && i < int(std::size(icons)); ++i)
            if (icons[i] && icons[i]->type == type) ++matching;
        if (matching > 1) EnsureTemplates(package, type, matching);
    }
    auto& tail = *reinterpret_cast<BYTE**>(static_cast<BYTE*>(map) + 0x158);
    const auto before = tail;
    originalCategory(map, type);
    if (type == 10 || worldLogEnabled) {
        unsigned registered = 0, visible = 0;
        for (auto node = tail; node && node != before && registered < 200;
             node = *reinterpret_cast<BYTE**>(node + 4)) {
            const auto image = *reinterpret_cast<Object*>(node + 8);
            const auto marker = *reinterpret_cast<const EventIcon* const*>(node + 0x2C);
            if (type == 10 && image && marker && SharedPalmontEntrance(*marker)) {
                // The list node's display position is separate from the
                // source location used for navigation.
                auto& x = *reinterpret_cast<float*>(node + 0xC);
                const auto y = *reinterpret_cast<const float*>(node + 0x10);
                x += 14.f;
                reinterpret_cast<void(__cdecl*)(Object, float, float)>(0x525050)(image, x, y);
            }
            if (image && !(image[7] & 1)) ++visible;
            ++registered;
        }
        if (worldLogEnabled)
            Log("PUBLIC_FACILITY_WORLD_MAP_REGISTERED type=%u icons=%u visible=%u", type, registered, visible);
    }
}

static unsigned RadarKey(unsigned type, unsigned slot) {
    return 0x7DF32B00u + type * facilitySlots + slot;
}

static void SeparateRadarShop(void* radar, Object object, const EventIcon& shop,
                              EventIcon* const* icons, int count) {
    if (!object || object[6] != 1 || (object[7] & 1)) return;
    const auto paired = std::any_of(icons, icons + count, [&shop](const EventIcon* icon) {
        if (!icon || icon->type != 8) return false;
        const auto delta = Sub(shop.position, icon->position);
        return delta.x * delta.x + delta.y * delta.y < 12.f * 12.f;
    });
    if (!paired) return;
    const auto data = static_cast<const BYTE*>(radar);
    const float cx = *reinterpret_cast<const float*>(data + 0xB8);
    const float cy = *reinterpret_cast<const float*>(data + 0xBC);
    float x = 0, y = 0;
    reinterpret_cast<void(__cdecl*)(Object, float*, float*)>(0x524EE0)(object, &x, &y);
    const float dx = x - cx, dy = y - cy;
    const float distance = std::hypot(dx, dy);
    constexpr float spacing = 11.f;
    if (distance > spacing) {
        x -= dx * spacing / distance;
        y -= dy * spacing / distance;
    } else {
        x += spacing;
    }
    // Keep the native marker coordinates for navigation and separate only the
    // two images when a safehouse and a shop share a physical entrance.
    reinterpret_cast<void(__cdecl*)(Object, float, float)>(0x525050)(object, x, y);
}

static void CollectDuringRadarUpdate(void* radar, RadarCollection& collection) {
    auto* previous = radarCollection;
    radarCollection = &collection;
    __try {
        originalRadar(radar, collection.player);
    } __finally {
        radarCollection = previous;
    }
}

static void __fastcall Radar(void* radar, void*, void* player) {
    RadarCollection collection;
    collection.player = player;
    CollectDuringRadarUpdate(radar, collection);
    const auto& icons = collection.icons;
    const int count = collection.count;
    if (!Active()) return;
    auto package = Package(radar);
    if (!package) {
        if (worldLogEnabled) {
            static bool reported = false;
            if (!reported) Log("PUBLIC_FACILITY_RADAR_WAIT package=unavailable enumerated=%d", count);
            reported = true;
        }
        return;
    }
    static Object owner = nullptr;
    static Object extra[radarTypes][facilitySlots]{};
    static Object firstExtra = nullptr;
    static unsigned firstExtraKey = 0;
    if (owner != package || (firstExtra && Find(package, firstExtraKey) != firstExtra)) {
        memset(extra, 0, sizeof(extra));
        firstExtra = nullptr;
        owner = package;
    }

    auto profile = *reinterpret_cast<BYTE**>(0x91CF90);
    auto options = profile ? *reinterpret_cast<BYTE**>(profile + 0x10) : nullptr;
    const auto visibility = options ? *reinterpret_cast<unsigned*>(options + 0x40) : 0;
    auto templates = reinterpret_cast<Object(*)[nativeRadarSlots]>(static_cast<BYTE*>(radar) + 0x118);
    const auto categories = reinterpret_cast<const unsigned*>(0x8F3ABC);
    const bool showSafehouses = (visibility & categories[8 * 5]) != 0;
    unsigned used[radarTypes]{};
    unsigned drawn[radarTypes]{};
    unsigned drawnExtra[radarTypes]{};
    for (int i = 0; i < count && i < int(std::size(icons)); ++i) {
        auto* icon = icons[i];
        if (!icon || icon->type < firstFacility || icon->type > hidingSpot ||
            !(visibility & categories[icon->type * 5])) continue;
        const auto type = icon->type;
        const auto category = type - firstFacility;
        const unsigned slot = used[category]++;
        if (slot >= facilitySlots) continue;
        if (slot < nativeRadarSlots && templates[type][slot]) {
            if (type == 10 && showSafehouses)
                SeparateRadarShop(radar, templates[type][slot], *icon, icons, count);
            if (worldLogEnabled && !(templates[type][slot][7] & 1)) ++drawn[category];
            continue;
        }
        auto& object = extra[category][slot];
        if (!object) {
            const auto& candidates = templates[type];
            const auto model = std::find_if(std::begin(candidates), std::end(candidates),
                                            [](Object candidate) { return candidate && candidate[6] == 1; });
            if (model != std::end(candidates)) {
                const auto key = RadarKey(type, slot);
                object = Find(package, key);
                if (!object)
                    if (auto* list = ParentList(package + 18, *model))
                        object = AddTemplate(package, list, *model, key);
                if (object && !firstExtra) {
                    firstExtra = object;
                    firstExtraKey = key;
                }
            }
        }
        if (object) {
            reinterpret_cast<void(__thiscall*)(void*, Object, EventIcon*)>(0x57A1F0)(radar, object, icon);
            if (type == 10 && showSafehouses)
                SeparateRadarShop(radar, object, *icon, icons, count);
            if (worldLogEnabled && !(object[7] & 1)) { ++drawn[category]; ++drawnExtra[category]; }
        }
    }
    for (unsigned type = firstFacility; type <= hidingSpot; ++type) {
        for (unsigned slot = used[type - firstFacility]; slot < facilitySlots; ++slot) {
            auto object = extra[type - firstFacility][slot];
            if (object && !(object[7] & 1))
                reinterpret_cast<void(__cdecl*)(void*)>(0x514C70)(object);
        }
    }
    if (worldLogEnabled) {
        static DWORD lastLog = 0;
        const DWORD now = GetTickCount();
        if (now - lastLog > 2000) {
            lastLog = now;
            Log("PUBLIC_FACILITY_RADAR mask=%08X listed=%d wrapped=%u safe=%u/%u(+%u) dealer=%u/%u(+%u) shop=%u/%u(+%u) hiding=%u/%u(+%u)",
                visibility, count, unsigned(collection.wrapped), drawn[0], used[0], drawnExtra[0],
                drawn[1], used[1], drawnExtra[1], drawn[2], used[2], drawnExtra[2], drawn[3], used[3], drawnExtra[3]);
        }
    }
}

static void Install() {
    const BYTE guard[] = {0x81,0xEC,0x28,0x03,0,0,0xA1,0x84,0xD8,0x92,0};
    auto target = reinterpret_cast<void*>(0x5486A0);
    if (memcmp(target, guard, sizeof(guard)) ||
        MH_CreateHook(target, Category, reinterpret_cast<void**>(&originalCategory)) != MH_OK)
        return;
    if (MH_EnableHook(target) != MH_OK) MH_RemoveHook(target);
    const BYTE radarGuard[] = {0x81,0xEC,0x6C,0x03,0,0,0x53,0x55,0x8B,0xE9};
    auto radar = reinterpret_cast<void*>(0x57A300);
    if (memcmp(radar, radarGuard, sizeof(radarGuard)) == 0 &&
        MH_CreateHook(radar, Radar, reinterpret_cast<void**>(&originalRadar)) == MH_OK &&
        MH_EnableHook(radar) != MH_OK)
        MH_RemoveHook(radar);
}
}
