#pragma once

struct TriCityFacility {
    unsigned type;
    Vec3 source;
    Vec3 ring;
    Vec3 exit;
    float heading;
};

// Match the original marker coordinates in the converted map-site bundle.
// The ring and departure points were checked against the converted city collision
// and road graph. Coordinates are in world order, before the physics transform.
static constexpr TriCityFacility triCityFacilityLayout[] = {
    {8, {3321.6487f, -6744.3721f, 5.0409f}, {3325.9997f, -6774.9665f, 4.9741f}, {3340.1891f, -6778.1251f, 4.9741f}, -12.5497f},
    {8, {1050.3170f, -8326.2980f, 405.7369f}, {1079.8811f, -8314.0521f, 406.3015f}, {1089.0378f, -8308.6740f, 406.4509f}, 30.4279f},
    {8, {5267.4802f, -7955.3158f, 23.9482f}, {5269.4311f, -7945.5079f, 23.9301f}, {5263.0325f, -7946.0798f, 23.7781f}, -174.8926f},
    {8, {5483.0037f, -8126.3494f, 17.4542f}, {5483.0037f, -8136.3494f, 17.3966f}, {5488.4295f, -8134.5672f, 17.4853f}, 18.1835f},
    {8, {5274.6520f, -7930.6640f, 23.9099f}, {5274.6520f, -7938.6640f, 23.9115f}, {5280.5513f, -7939.9276f, 23.6884f}, -12.0902f},
    {8, {5106.4415f, -7840.1327f, 22.4018f}, {5114.2878f, -7841.6934f, 22.3871f}, {5118.7104f, -7839.3328f, 22.4275f}, 28.0912f},
    {9, {5088.4144f, -2270.4729f, 6.1455f}, {5078.6065f, -2272.4238f, 6.0182f}, {5081.9964f, -2276.1322f, 5.9841f}, -47.5690f},
    {9, {5777.3464f, -2765.1200f, 4.9577f}, {5767.3688f, -2758.4532f, 4.1312f}, {5761.4919f, -2758.5172f, 4.0991f}, -179.3758f},
    {9, {4597.8834f, -2521.6561f, 5.0500f}, {4602.3280f, -2515.0043f, 5.0000f}, {4597.4372f, -2510.0258f, 5.0163f}, 134.4905f},
    {9, {7728.6376f, -6856.2142f, 50.4144f}, {7731.6991f, -6848.8232f, 50.4784f}, {7732.0561f, -6842.1121f, 50.7095f}, 86.9550f},
    {9, {970.8378f, -5215.5814f, 179.3195f}, {992.1346f, -5226.4849f, 179.7823f}, {996.2691f, -5234.3083f, 180.0372f}, -62.1445f},
    {9, {430.4406f, -5229.2630f, 190.1583f}, {421.2018f, -5225.4362f, 190.2043f}, {396.0028f, -5217.4976f, 189.8413f}, 162.5137f},
    {10, {5120.6752f, -2745.0399f, 5.0017f}, {5113.2842f, -2741.9784f, 4.9615f}, {5107.7373f, -2742.2983f, 4.9244f}, -176.7001f},
};
static std::vector<const TriCityFacility*> publicCityFacilities;

static Vec3 TriCityGamePosition(Vec3 point) {
    return {-point.y, point.z, point.x};
}

static unsigned TriCityFacilityNumber(const TriCityFacility& facility) {
    return static_cast<unsigned>(&facility - triCityFacilityLayout) + 1;
}

static const TriCityFacility* FindTriCityFacility(unsigned type, Vec3 source) {
    for (const auto& facility : triCityFacilityLayout) {
        const auto offset = Sub(facility.source, source);
        if (facility.type == type && Dot(offset, offset) < .01f) return &facility;
    }
    return nullptr;
}
