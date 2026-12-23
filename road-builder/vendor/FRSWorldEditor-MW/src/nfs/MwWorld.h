#pragma once
#include "core/Math.h"
#include "nfs/ChunkReader.h"
#include <array>
#include <vector>
namespace nfs {
// MW CARP and WMC use (-Y, Z, X) relative to FRS's Z-up track space.
inline Vec3 MwToEditor(const Vec3& p) { return {p.z, -p.x, p.y}; }
inline Vec3 EditorToMw(const Vec3& p) { return {-p.y, p.z, p.x}; }

struct MwRoadGraph {
    struct LaneProfile {
        std::array<u32, 15> lanes{};
        u8 count = 0, divider = 0;
    };
    struct Segment {
        Vec3 controlA, controlB;
        bool trafficLanesAtBothEnds = false;
        u16 flags = 0;
        Vec3 lateralA, lateralB;
    };
    std::vector<Vec3> nodes;
    std::vector<std::array<u16, 2>> edges;
    std::vector<std::vector<u16>> links;
    std::vector<Segment> segments;
    std::vector<bool> trafficAtNode;
    std::vector<LaneProfile> laneProfiles;
    std::vector<i16> profileAtNode;
    bool hasLaneProfiles = false;
    size_t trafficSegments = 0;

    bool Parse(ByteSpan layout);
    size_t NearestNode(const Vec3& point, float horizontal, float vertical) const;
};

}
