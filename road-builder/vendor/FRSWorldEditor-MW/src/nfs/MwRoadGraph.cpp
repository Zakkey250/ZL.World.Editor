#include "nfs/MwWorld.h"
#include <algorithm>
#include <cmath>
#include <set>
namespace nfs {
namespace {
Vec3 Vector(ByteSpan bytes, size_t at) {
    return {bytes.read<float>(at), bytes.read<float>(at + 4), bytes.read<float>(at + 8)};
}

bool Finite(const Vec3& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

}
bool MwRoadGraph::Parse(ByteSpan layout) {
    *this = {};
    ByteSpan carp;
    ChunkReader reader(layout, 0);
    reader.SetSkipZeroPadding(false);
    Chunk chunk;
    while (reader.Next(chunk)) if (chunk.id == 0x3B800) { carp = chunk.raw; break; }
    size_t marker = 0;
    while (marker + 4 <= std::min<size_t>(128, carp.size) && carp.read<u32>(marker) != 0x43415250)
        ++marker;
    if (marker + 16 > carp.size || marker + 4 > 128 || carp.read<u32>(marker) != 0x43415250) return false;

    ByteSpan nodeTable, edgeTable, profileTable;
    bool terminated = false;
    for (size_t at = marker + 16; at + 16 <= std::min(carp.size, marker + 4096); at += 16) {
        const u32 tag = carp.read<u32>(at);
        if (tag == 0xAAAAAAAA) { terminated = true; break; }
        const size_t stride = tag == 0x524E6E64 ? 32 : tag == 0x524E7367 ? 22 : tag == 0x524E7066 ? 64 : 0;
        if (!stride) continue;
        const u32 packed = carp.read<u32>(at + 4), count = carp.read<u32>(at + 8);
        const u64 start = u64(at) + carp.read<u32>(at + 12);
        const u64 size = u64(count) * stride;
        if ((packed & 255) != 2 || packed >> 8 != size || count > 65535 ||
            start < at + 16 || start + size > carp.size) return false;
        auto& table = stride == 32 ? nodeTable : stride == 22 ? edgeTable : profileTable;
        if (!table.empty()) return false;
        table = carp.sub(static_cast<size_t>(start), static_cast<size_t>(size));
    }
    if (!terminated || nodeTable.empty() || edgeTable.empty()) return false;
    MwRoadGraph graph;
    graph.nodes.reserve(nodeTable.size / 32);
    graph.edges.reserve(edgeTable.size / 22);
    graph.segments.reserve(edgeTable.size / 22);
    graph.links.resize(nodeTable.size / 32);
    std::vector<bool> trafficProfiles(profileTable.size / 64);
    for (size_t i = 0; i < trafficProfiles.size(); ++i) {
        const auto profile = profileTable.sub(i * 64, 64);
        const u8 laneCount = profile.read<u8>(0);
        LaneProfile decoded;
        if (laneCount > 15 || profile.read<u8>(1) > laneCount) return false;
        decoded.count = laneCount;
        decoded.divider = profile.read<u8>(1);
        for (size_t lane = 0; lane < 15; ++lane) decoded.lanes[lane] = profile.read<u32>(4 + lane * 4);
        graph.laneProfiles.push_back(decoded);
        // MW's lane filter looks up the low nibble of each RNpf lane word.
        // The ordinary traffic lane mask in speed.exe (0x8B5AA0 table) is 1 << 1.
        for (size_t lane = 0; lane < laneCount; ++lane)
            if ((profile.read<u32>(4 + lane * 4) & 15) == 1) trafficProfiles[i] = true;
    }
    graph.hasLaneProfiles = !trafficProfiles.empty();
    graph.trafficAtNode.resize(graph.links.size());
    for (size_t i = 0; i < graph.links.size(); ++i) {
        const auto node = nodeTable.sub(i * 32, 32);
        const Vec3 pos = MwToEditor(Vector(node, 0));
        const u8 count = node.read<u8>(16);
        if (!Finite(pos) || node.read<u16>(12) != i || count > 7) return false;
        graph.nodes.push_back(pos);
        const i16 profile = node.read<i16>(14);
        graph.profileAtNode.push_back(profile);
        if (profile >= 0 && size_t(profile) < trafficProfiles.size()) graph.trafficAtNode[i] = trafficProfiles[profile];
        for (size_t n = 0; n < count; ++n) {
            const auto index = node.read<u16>(18 + n * 2);
            if (index >= edgeTable.size / 22 || std::find(graph.links[i].begin(), graph.links[i].end(), index) != graph.links[i].end())
                return false;
            graph.links[i].push_back(index);
        }
    }
    for (size_t i = 0; i < edgeTable.size / 22; ++i) {
        const auto edge = edgeTable.sub(i * 22, 22);
        const auto a = edge.read<u16>(0), b = edge.read<u16>(2);
        if (a >= graph.nodes.size() || b >= graph.nodes.size() || a == b || edge.read<u16>(8) != i)
            return false;
        graph.edges.push_back({a, b});
        // Native setup at 0x765770 pairs +14/+19 with node A and +12/+16
        // with node B. Both are added without negation. 0x88d540 initializes
        // the length scale to 500/65535, not 500/65536.
        const auto control = [&](const Vec3& node, size_t lengthAt, size_t tangentAt) {
            const float scale = float(edge.read<u16>(lengthAt)) * ((500.f / 65535.f) / 127.f);
            const Vec3 outward{float(edge.read<i8>(tangentAt)), float(edge.read<i8>(tangentAt + 1)),
                               float(edge.read<i8>(tangentAt + 2))};
            return node + MwToEditor(outward) * scale;
        };
        const bool traffic = graph.trafficAtNode[a] && graph.trafficAtNode[b];
        const bool curved = (edge.read<u16>(10) & 0x100) != 0;
        const auto delta = (graph.nodes[b] - graph.nodes[a]) * (1.f / 3);
        graph.segments.push_back({curved ? control(graph.nodes[a], 14, 19) : graph.nodes[a] + delta,
                                  curved ? control(graph.nodes[b], 12, 16) : graph.nodes[b] - delta, traffic, edge.read<u16>(10),
                                  MwToEditor({edge.read<i8>(21) / 127.f, 0, -edge.read<i8>(19) / 127.f}),
                                  MwToEditor({-edge.read<i8>(18) / 127.f, 0, edge.read<i8>(16) / 127.f})});
        if (traffic) ++graph.trafficSegments;
        for (const auto endpoint : {a, b})
            if (std::find(graph.links[endpoint].begin(), graph.links[endpoint].end(), i) == graph.links[endpoint].end())
                return false;
    }
    for (size_t i = 0; i < graph.links.size(); ++i)
        for (const auto edge : graph.links[i])
            if (graph.edges[edge][0] != i && graph.edges[edge][1] != i) return false;
    *this = std::move(graph);
    return true;
}

size_t MwRoadGraph::NearestNode(const Vec3& point, float horizontal, float vertical) const {
    size_t best = SIZE_MAX;
    float distance = horizontal * horizontal + vertical * vertical;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const Vec3 offset = nodes[i] - point;
        if (std::abs(offset.z) > vertical || offset.x * offset.x + offset.y * offset.y > horizontal * horizontal)
            continue;
        const float candidate = Dot(offset, offset);
        if (candidate <= distance) { distance = candidate; best = i; }
    }
    return best;
}

}
