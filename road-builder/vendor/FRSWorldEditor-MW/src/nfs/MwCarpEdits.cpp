#include "nfs/MwCarpEdits.h"

#include "nfs/ChunkReader.h"
#include "nfs/MwDistrictPaths.h"
#include "json.hpp"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace nfs {
namespace {

using Json = nlohmann::json;
using Bytes = std::vector<u8>;
using Link = MwCarpEdits::Link;

Link Pair(u16 a, u16 b) { return std::minmax(a, b); }

bool Finite(const Vec3& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

void Require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

template<class T>
void Put(Bytes& data, size_t at, T value) {
    std::memcpy(data.data() + at, &value, sizeof(value));
}

template<class T>
void Append(Bytes& data, T value) {
    const auto at = data.size();
    data.resize(at + sizeof(value));
    Put(data, at, value);
}

struct Table {
    size_t row = 0;
    u32 count = 0;
    Bytes data;
};

constexpr u32 kCarp = 0x3B800;
constexpr u32 kTables[] = {0x4347636E, 0x43477264, 0x524E6864, 0x524E6E64, 0x524E7066, 0x524E7264, 0x524E7367};
enum { kCells, kGrid, kHeader, kNodes, kProfiles, kRoads, kEdges };

std::array<Table, 7> ReadTables(ByteSpan data, size_t& directoryEnd) {
    size_t marker = 0;
    while (marker + 16 <= std::min<size_t>(128, data.size) && data.read<u32>(marker) != 0x43415250) ++marker;
    Require(data.read<u32>(marker) == 0x43415250, "CARP signature missing");
    std::array<Table, 7> tables;
    size_t firstData = data.size;
    bool end = false;
    for (size_t at = marker + 16; at + 16 <= std::min<size_t>(data.size, 4096); at += 16) {
        const auto tag = data.read<u32>(at), packed = data.read<u32>(at + 4);
        if (tag == 0xAAAAAAAA) { end = true; directoryEnd = at + 16; break; }
        if ((packed & 255) != 2) continue;
        const auto known = std::find(std::begin(kTables), std::end(kTables), tag);
        Require(known != std::end(kTables), "Unsupported CARP data table");
        const size_t first = at + data.read<u32>(at + 12), size = packed >> 8;
        auto& table = tables[known - std::begin(kTables)];
        Require(!table.row && first >= at + 16 && first <= data.size && size <= data.size - first,
                "Invalid CARP table extent");
        table = {at, data.read<u32>(at + 8), Bytes(data.data + first, data.data + first + size)};
        firstData = std::min(firstData, first);
    }
    Require(end && std::all_of(tables.begin(), tables.end(), [](const Table& table) { return table.row != 0; }) &&
            directoryEnd <= firstData, "Unsupported CARP directory");
    // Preserve the directory and its padding until the earliest table.
    directoryEnd = firstData;
    return tables;
}

u16 NativeLength(float metres) {
    const auto units = std::round(metres * (65535.f / 1000.f));
    Require(units >= 1.0f && units <= 65535.0f, "CARP segment length is outside the native range");
    return static_cast<u16>(units);
}

constexpr float laneMetresPerUnit = 100.f / 8191.f;
float LaneWidth(u32 word) {
    const i32 bits = (word >> 4) & 0x3fff;
    return float(bits >= 8192 ? bits - 16384 : bits) * laneMetresPerUnit;
}
float LaneOffset(u32 word) { return float(i32(word) >> 18) * laneMetresPerUnit; }
u32 LaneWord(float width, float offset, u32 kind) {
    const auto units = [](float metres) { return u32(i32(std::round(metres / laneMetresPerUnit))) & 0x3fff; };
    return kind | (units(width) << 4) | (units(offset) << 18);
}

std::array<float, 129> CurveDistances(const MwCarpEdits::Curve& curve) {
    std::array<float, 129> distance{};
    Vec3 previous = curve.a;
    for (size_t i = 1; i < distance.size(); ++i) {
        const Vec3 next = curve.At(float(i) / float(distance.size() - 1));
        distance[i] = distance[i - 1] + Length(next - previous);
        previous = next;
    }
    return distance;
}

} // namespace

Vec3 MwCarpEdits::Position(const MwRoadGraph& graph, u16 node) const {
    const auto it = moved.find(node);
    return it != moved.end() ? it->second : node < graph.nodes.size() ? graph.nodes[node] : newNodes.at(node - graph.nodes.size());
}

u16 MwCarpEdits::AddNode(const MwRoadGraph& graph, const Vec3& position, u16 copyFrom) {
    if (!Finite(position) || NodeCount(graph) >= 32767) return UINT16_MAX;
    const auto id = u16(NodeCount(graph));
    newNodes.push_back(position);
    if (copyFrom < id) profiles[id] = Profile(graph, copyFrom);
    return id;
}

MwRoadGraph::LaneProfile MwCarpEdits::Profile(const MwRoadGraph& graph, u16 node) const {
    if (const auto it = profiles.find(node); it != profiles.end()) return it->second;
    if (node < graph.profileAtNode.size()) {
        const auto id = graph.profileAtNode[node];
        if (id >= 0 && size_t(id) < graph.laneProfiles.size()) return graph.laneProfiles[id];
    }
    return {};
}

MwCarpEdits::LaneSection MwCarpEdits::LaneSectionOf(const MwRoadGraph& graph, u16 node, bool flipped) const {
    const auto profile = Profile(graph, node);
    LaneSection result;
    float low = 100.f, high = -100.f, totalWidth = 0.f;
    float forwardInner = FLT_MAX, backwardInner = -FLT_MAX;
    for (u8 i = 0; i < profile.count; ++i) {
        const auto word = profile.lanes[i];
        if ((word & 15) > 1) continue;
        const bool forward = (i < profile.divider) == flipped;
        ++(forward ? result.forward : result.backward);
        const float width = std::max(0.f, LaneWidth(word));
        const float offset = LaneOffset(word) * (forward ? 1.f : -1.f);
        totalWidth += width;
        low = std::min(low, offset - width * .5f);
        high = std::max(high, offset + width * .5f);
        if (forward) forwardInner = std::min(forwardInner, offset - width * .5f);
        else backwardInner = std::max(backwardInner, offset + width * .5f);
        result.traffic |= (word & 15) == 1;
    }
    if (const int count = result.forward + result.backward) {
        result.width = totalWidth / count;
        result.shift = (low + high) * .5f;
    }
    // Negative values describe overlapping inner lanes in existing data.
    if (result.forward && result.backward) result.median = forwardInner - backwardInner;
    return result;
}

bool MwCarpEdits::SetLaneSection(const MwRoadGraph& graph, u16 node, bool flipped, const LaneSection& value, unsigned fields) {
    if (!fields || node >= NodeCount(graph) || deletedNodes.count(node)) return false;
    const auto current = Profile(graph, node);
    const auto before = LaneSectionOf(graph, node, flipped);
    const bool reshape = fields & (Forward | Backward | Width);
    if (!std::isfinite(value.shift) || value.forward < 0 || value.backward < 0 ||
        value.forward > 15 || value.backward > 15 ||
        ((fields & Median) && (!value.forward || !value.backward || !std::isfinite(value.median) || value.median < 0.f)) ||
        (reshape && (!std::isfinite(value.width) || value.width < .05f || value.width > 99.f))) return false;
    const float median = value.forward && value.backward ? std::max(0.f, value.median) : 0.f;

    auto edited = current;
    if (!reshape) {
        for (u8 i = 0; i < current.count; ++i) {
            const auto word = current.lanes[i];
            if ((word & 15) > 1) continue;
            const u32 kind = fields & Traffic ? u32(value.traffic) : word & 15;
            if (!(fields & (Shift | Median))) {
                edited.lanes[i] = (word & ~15u) | kind;
                continue;
            }
            const float sign = ((i < current.divider) == flipped) ? 1.f : -1.f;
            const float medianChange = fields & Median ? (median - before.median) * .5f : 0.f;
            const float offset = LaneOffset(word) + (value.shift - before.shift) * sign + medianChange;
            if (std::abs(offset) > 99.99f) return false;
            edited.lanes[i] = LaneWord(LaneWidth(word), offset, kind);
        }
    } else {
        edited = {};
        const auto add = [&](u32 word, bool first) {
            if (edited.count == edited.lanes.size()) return false;
            edited.lanes[edited.count++] = word;
            if (first) ++edited.divider;
            return true;
        };
        for (bool first : {true, false}) {
            const bool forward = first == flipped;
            const auto begin = first ? u8(0) : current.divider;
            const auto end = first ? current.divider : current.count;
            std::vector<u32> lanes;
            for (u8 i = begin; i < end; ++i) {
                const auto word = current.lanes[i];
                if ((word & 15) <= 1) lanes.push_back(word);
                else if (!add(word, first)) return false;
            }
            const float sign = forward ? 1.f : -1.f;
            std::stable_sort(lanes.begin(), lanes.end(), [](u32 a, u32 b) { return LaneOffset(a) < LaneOffset(b); });
            const int count = forward ? value.forward : value.backward;
            const float left = value.shift - .5f * (float(value.forward + value.backward) * value.width + median);
            for (int i = 0; i < count; ++i) {
                const auto rank = size_t(forward ? i : count - 1 - i);
                const u32 kind = ((fields & Traffic) || rank >= lanes.size()) ? u32(value.traffic) : lanes[rank] & 15;
                const float offset = left + value.width * (float(forward ? i + value.backward : i) + .5f) + (forward ? median : 0.f);
                if (std::abs(offset) > 99.99f || !add(LaneWord(value.width, offset * sign, kind), first)) return false;
            }
        }
    }
    if (edited.count == current.count && edited.divider == current.divider && edited.lanes == current.lanes) return false;
    profiles[node] = edited;
    laneProfileOverrides.insert(node);
    return true;
}

float MwCarpEdits::CurveLength(const MwRoadGraph& graph, Link link) const {
    return CurveDistances(CurveOf(graph, link)).back();
}

std::optional<MwCarpEdits::Link> MwCarpEdits::SetLaneTaper(const MwRoadGraph& graph, Link link, float metres) {
    link = Pair(link.first, link.second);
    if (!HasLink(graph, link) || !std::isfinite(metres) || metres < 1.f) return {};
    const auto flags = LaneOrientation(graph, link);
    const auto a = LaneSectionOf(graph, link.first, (flags & 0x400) != 0);
    const auto b = LaneSectionOf(graph, link.second, (flags & 0x200) != 0);
    if (a.forward == b.forward && a.backward == b.backward && std::abs(a.width-b.width) < .02f &&
        std::abs(a.shift-b.shift) < .02f && std::abs(a.median-b.median) < .02f) return {};
    const auto distances = CurveDistances(CurveOf(graph, link));
    if (metres > distances.back() - 1.f) return {};
    const bool atStart = a.forward + a.backward < b.forward + b.backward;
    const float at = atStart ? metres : distances.back() - metres;
    const auto next = std::lower_bound(distances.begin(), distances.end(), at);
    const float t = (float(next - distances.begin() - 1) + (at - next[-1]) / (*next - next[-1])) /
                    float(distances.size() - 1);
    auto profile = Profile(graph, atStart ? link.second : link.first);
    if (atStart && bool(flags & 0x400) != bool(flags & 0x200)) {
        std::rotate(profile.lanes.begin(), profile.lanes.begin() + profile.divider, profile.lanes.begin() + profile.count);
        profile.divider = profile.count - profile.divider;
    }
    const auto middle = Split(graph, link, t);
    if (middle == UINT16_MAX) return {};
    profiles[middle] = profile;
    laneProfileOverrides.insert(middle);
    return Pair(atStart ? link.first : link.second, middle);
}

u16 MwCarpEdits::LaneOrientation(const MwRoadGraph& graph, Link link) const {
    link = Pair(link.first, link.second);
    if (const auto it = laneOrientations.find(link); it != laneOrientations.end()) return it->second;
    if (link.first < graph.links.size()) for (u16 edge : graph.links[link.first]) {
        const auto ends = graph.edges[edge];
        if (ends[0] != link.second && ends[1] != link.second) continue;
        const auto flags = graph.segments[edge].flags;
        return ends[0] == link.first ? flags & 0x600 : u16((((flags & 0x200) << 1) | ((flags & 0x400) >> 1)) ^ 0x600);
    }
    return 0;
}

bool MwCarpEdits::SetTraffic(const MwRoadGraph& graph,Link link,bool enabled) {
    link=Pair(link.first,link.second);if(!HasLink(graph,link)||SplineLink(link))return false;
    std::array<MwRoadGraph::LaneProfile,2> changed{Profile(graph,link.first),Profile(graph,link.second)};
    for(auto& p:changed) {
        if(!p.count||p.count>15)return false;
        for(u8 i=0;i<p.count;++i) {
            const auto kind=p.lanes[i]&15;
            if(kind==(enabled ? 0u : 1u))p.lanes[i]=(p.lanes[i]&~15u)|(enabled ? 1u : 0u);
        }
    }
    profiles[link.first]=changed[0];profiles[link.second]=changed[1];return true;
}

bool MwCarpEdits::SetOneWay(const MwRoadGraph& graph,Link link,bool forward) {
    link=Pair(link.first,link.second);if(!HasLink(graph,link)||SplineLink(link))return false;
    std::array<MwRoadGraph::LaneProfile,2> changed{Profile(graph,link.first),Profile(graph,link.second)};
    const auto flags=LaneOrientation(graph,link);
    for(int end=0;end<2;++end) {
        auto& p=changed[end];bool traffic=false;
        for(u8 i=0;i<p.count;++i)traffic|=(p.lanes[i]&15)==1;
        if(!p.count||!traffic)return false;
        const bool flipped=(flags&(end ? 0x200 : 0x400))!=0;
        const u8 divider=(forward==flipped) ? p.count : 0;
        for(u8 i=0;i<p.count;++i)if((i<p.divider)!=(i<divider)) {
            const i32 offset=i32(p.lanes[i])>>18;
            // Negating the direction encoding preserves the physical lane position.
            if(offset== -8192)return false;
            p.lanes[i]=(p.lanes[i]&0x3ffffu)|((u32(-offset)&0x3fff)<<18);
        }
        p.divider=divider;
    }
    profiles[link.first]=changed[0];profiles[link.second]=changed[1];return true;
}

std::vector<MwCarpEdits::LanePath> MwCarpEdits::LanePaths(const MwRoadGraph& graph, Link link) const {
    link = Pair(link.first, link.second);
    if (!HasLink(graph, link)) return {};
    const auto shape = CurveOf(graph, link);
    const auto flags = LaneOrientation(graph, link);
    struct Lane { u8 index; float offset, width; };
    std::array<std::array<std::vector<Lane>, 2>, 2> ends;
    for (int end = 0; end < 2; ++end) {
        const auto p = Profile(graph, end ? link.second : link.first);
        const bool flipped = (flags & (end ? 0x200 : 0x400)) != 0;
        for (u8 i = 0; i < p.count; ++i) {
            const u32 word = p.lanes[i];
            if ((word & 15) != 1) continue;
            const bool firstSide = i < p.divider;
            const float offset = float(i32(word) >> 18) * (100.f / 8191.f) * (firstSide != flipped ? -1.f : 1.f);
            const auto widthBits = i32((word >> 4) & 0x3fff);
            const float width = float(widthBits >= 8192 ? widthBits - 16384 : widthBits) * (100.f / 8191.f);
            ends[end][firstSide != flipped ? 0 : 1].push_back({i, offset, width});
        }
        for (auto& lanes : ends[end]) std::sort(lanes.begin(), lanes.end(), [](const Lane& a, const Lane& b) {
            return std::abs(a.offset) < std::abs(b.offset);
        });
    }
    // Exact native endpoint lateral vectors (0x765510), then native handle
    // scaling by the lane endpoint distance / centre endpoint distance.
    const auto side = [](Vec3 tangent) { return Vec3{tangent.y, -tangent.x, 0}; };
    const auto direction = [](Vec3 tangent) { const float length = Length(tangent); return length > .0001f ? tangent * (1 / length) : Vec3{}; };
    Vec3 sideA = side(direction(shape.c - shape.a)), sideB = side(direction(shape.b - shape.d));
    if (!controls.count(link) && link.first < graph.links.size()) for (u16 edge : graph.links[link.first]) {
        const auto nodes = graph.edges[edge];
        if (nodes[0] != link.second && nodes[1] != link.second) continue;
        const auto& segment = graph.segments[edge];
        const bool reverse = nodes[0] != link.first;
        sideA = reverse ? segment.lateralB * -1 : segment.lateralA;
        sideB = reverse ? segment.lateralA * -1 : segment.lateralB;
        break;
    }
    const float span = std::max(.01f, Length(shape.b - shape.a));
    std::vector<LanePath> result;
    for (int dir = 0; dir < 2; ++dir) {
        const auto& a = ends[0][dir]; const auto& b = ends[1][dir];
        if (a.empty() || b.empty()) continue;
        for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
            const auto& x = a[std::min(i, a.size() - 1)]; const auto& y = b[std::min(i, b.size() - 1)];
            const auto start = shape.a + sideA * x.offset, finish = shape.b + sideB * y.offset;
            const float ratio = std::max(.01f, Length(finish - start)) / span;
            result.push_back({{start, start + (shape.c - shape.a) * ratio, finish + (shape.d - shape.b) * ratio, finish},
                              dir != 0, x.index, y.index, x.width, y.width});
        }
    }
    return result;
}

u16 MwCarpEdits::Split(const MwRoadGraph& graph, Link link, float parameter) {
    link = Pair(link.first, link.second);
    if (!HasLink(graph, link) || !(parameter > 0.f && parameter < 1.f)) return UINT16_MAX;
    for(const auto& entry:splines)if(entry.second.nodes.size()>=129)
        for(size_t i=1;i<entry.second.nodes.size();++i)if(Pair(entry.second.nodes[i-1],entry.second.nodes[i])==link)return UINT16_MAX;
    const auto before = *this;
    const auto c = CurveOf(graph, link);
    auto source = c;
    const auto nodeOffset = [&](u16 n) { const auto it = before.splineNodeOffsets.find(n); return it == before.splineNodeOffsets.end() ? Vec3{} : it->second; };
    const auto offsetA = nodeOffset(link.first), offsetB = nodeOffset(link.second);
    source.a = source.a - offsetA; source.c = source.c - offsetA;
    source.b = source.b - offsetB; source.d = source.d - offsetB;
    const auto correction = before.splineCurveDeltas.find(link);
    if (correction != before.splineCurveDeltas.end()) {
        source.c = source.c - correction->second[0]; source.d = source.d - correction->second[1];
    }
    const auto lerp = [parameter](Vec3 a, Vec3 b) { return a + (b - a) * parameter; };
    const auto ac = lerp(c.a, c.c), cd = lerp(c.c, c.d), db = lerp(c.d, c.b);
    const auto left = lerp(ac, cd), right = lerp(cd, db);
    const auto middle = lerp(left, right);
    const u16 flags = LaneOrientation(graph, link);
    std::optional<u16> edgeSource;
    if (const auto it = sourceEdges.find(link); it != sourceEdges.end()) {
        edgeSource = it->second;
    } else if (!added.count(link) && link.first < graph.links.size()) {
        for (const auto edge : graph.links[link.first]) {
            const auto ends = graph.edges[edge];
            if (!removed.count(edge) && (ends[0] == link.second || ends[1] == link.second)) {
                edgeSource = edge;
                break;
            }
        }
    }
    const auto node = AddNode(graph, middle, link.first);
    if (node == UINT16_MAX) return node;
    Disconnect(graph, link.first, link.second);
    if (!Connect(graph, link.first, node) || !Connect(graph, node, link.second)) { *this = before; return UINT16_MAX; }
    if (edgeSource) {
        sourceEdges[Pair(link.first, node)] = *edgeSource;
        sourceEdges[Pair(link.second, node)] = *edgeSource;
    }
    MoveHandle(graph, Pair(link.first, node), false, ac); MoveHandle(graph, Pair(link.first, node), true, left);
    MoveHandle(graph, Pair(link.second, node), false, db); MoveHandle(graph, Pair(link.second, node), true, right);
    laneOrientations[Pair(link.first, node)] = u16((flags & 0x400) | ((flags & 0x400) >> 1));
    laneOrientations[Pair(link.second, node)] = u16((((flags & 0x200) << 1) | ((flags & 0x400) >> 1)) ^ 0x600);
    for (const auto& entry : before.splines) {
        auto binding = entry.second;
        for (size_t i = 1; i < binding.nodes.size(); ++i) if (Pair(binding.nodes[i-1],binding.nodes[i]) == link) {
            if (binding.parameters.empty()) for (size_t k=0;k<binding.nodes.size();++k) binding.parameters.push_back(float(k)/float(binding.nodes.size()-1));
            const float proportion = binding.nodes[i-1] == link.first ? parameter : 1.f - parameter;
            const float t = binding.parameters[i-1] + (binding.parameters[i] - binding.parameters[i-1]) * proportion;
            binding.nodes.insert(binding.nodes.begin()+i,node);
            binding.parameters.insert(binding.parameters.begin()+i,t);
            splines[entry.first]=std::move(binding);
            if (!before.detachedSplines.count(entry.first)) detachedSplines.erase(entry.first);
            break;
        }
    }
    if (before.SplineLink(link) && (correction != before.splineCurveDeltas.end() || Length(offsetA) > .00001f || Length(offsetB) > .00001f)) {
        const auto anchor = source.At(parameter), offset = middle - anchor;
        splineNodeOffsets[node] = offset;
        const auto ac0 = lerp(source.a, source.c), cd0 = lerp(source.c, source.d), db0 = lerp(source.d, source.b);
        const auto left0 = lerp(ac0, cd0), right0 = lerp(cd0, db0);
        controls[Pair(link.first,node)] = {ac - c.a,left - middle};
        controls[Pair(link.second,node)] = {db - c.b,right - middle};
        splineCurveDeltas[Pair(link.first,node)] = {ac - ac0 - offsetA, left - left0 - offset};
        splineCurveDeltas[Pair(link.second,node)] = {db - db0 - offsetB, right - right0 - offset};
    }
    return node;
}

bool MwCarpEdits::AddBranch(const MwRoadGraph& graph, Link origin, const Vec3& position, u16 target,
                          u16& junction, u16& endpoint, std::wstring& error) {
    error.clear();
    auto draft=*this;
    const bool split=origin.first!=origin.second;
    if ((!split && (origin.first>=NodeCount(graph)||deletedNodes.count(origin.first))) ||
        (split && !HasLink(graph,origin))) { error=L"分岐元の点または区間を1つ選択してください";return false; }
    const u16 source=split ? draft.Split(graph,origin) : origin.first;
    if (source==UINT16_MAX) { error=L"分岐点を作れません。点数の上限と区間の長さを確認してください";return false; }
    if (draft.Degree(graph,source)>=7) { error=L"分岐元は接続数の上限7本に達しています";return false; }
    if (target!=UINT16_MAX && (target>=NodeCount(graph)||deletedNodes.count(target)||target==source||draft.Degree(graph,target)>=7)) {
        error=L"接続先の点または接続数を確認してください";return false;
    }
    const auto destination=target==UINT16_MAX ? position : draft.Position(graph,target);
    const float distance=Length(destination-draft.Position(graph,source));
    if (!Finite(destination)||distance<.1f||distance>999.f) {
        error=L"分岐先は分岐元から0.1m〜999mの範囲で指定してください";return false;
    }
    if (target!=UINT16_MAX && draft.HasLink(graph,{source,target})) { error=L"この2点はすでに接続されています";return false; }
    const auto tip=target==UINT16_MAX ? draft.AddNode(graph,destination,source) : target;
    if (tip==UINT16_MAX||!draft.Connect(graph,source,tip)) { error=L"分岐を追加できません。点数・接続数・距離を確認してください";return false; }
    *this=std::move(draft);junction=source;endpoint=tip;return true;
}

u16 MwCarpEdits::Extend(const MwRoadGraph& graph, u16 node, float distance) {
    if (node >= NodeCount(graph) || deletedNodes.count(node) || Degree(graph, node) >= 7 || !std::isfinite(distance) || distance < .1f || distance > 500)
        return UINT16_MAX;
    Vec3 direction{1, 0, 0}; bool found = false, flipped = false;
    const auto inspect = [&](Link link) {
        if (found || (link.first != node && link.second != node) || !HasLink(graph, link)) return;
        const auto c = CurveOf(graph, link);
        direction = node == link.first ? c.a - c.c : c.b - c.d;
        if (Length(direction) < .001f) direction = Position(graph, node) - Position(graph, node == link.first ? link.second : link.first);
        const auto flags = LaneOrientation(graph, link);
        flipped = node == link.first ? (flags & 0x400) == 0 : (flags & 0x200) != 0;
        found = true;
    };
    if (node < graph.links.size()) for (u16 id : graph.links[node]) { const auto e = graph.edges[id]; inspect(Pair(e[0], e[1])); }
    for (auto link : added) inspect(link);
    const float length = Length(direction);
    if (length < .001f) return UINT16_MAX;
    const auto id = AddNode(graph, Position(graph, node) + direction * (distance / length), node);
    if (id == UINT16_MAX) return id;
    if (!Connect(graph, node, id)) { profiles.erase(id); newNodes.pop_back(); return UINT16_MAX; }
    laneOrientations[{node, id}] = flipped ? 0x600 : 0;
    return id;
}

bool MwCarpEdits::Move(const MwRoadGraph& graph, u16 node, const Vec3& position) {
    if (node >= NodeCount(graph) || deletedNodes.count(node) || !Finite(position) || Length(position - Position(graph, node)) < 0.0001f)
        return false;
    if (node >= graph.nodes.size()) { newNodes[node - graph.nodes.size()] = position; return true; }
    if (Length(position - graph.nodes[node]) < 0.0001f) moved.erase(node);
    else moved[node] = position;
    return true;
}

bool MwCarpEdits::SetElevation(const MwRoadGraph& graph, u16 node, float height) {
    if (node >= NodeCount(graph)) return false;
    auto point = Position(graph, node);
    const float change = height - point.z;
    point.z = height;
    if (!Move(graph, node, point)) return false;
    if (SplineNode(node)) splineNodeOffsets[node].z += change;
    return true;
}

size_t MwCarpEdits::Degree(const MwRoadGraph& graph, u16 node) const {
    size_t count = 0;
    if (node < graph.links.size()) for (u16 id : graph.links[node]) count += !removed.count(id);
    for (const auto& [a, b] : added) count += a == node || b == node;
    return count;
}

bool MwCarpEdits::Connect(const MwRoadGraph& graph, u16 a, u16 b) {
    if (a == b || a >= NodeCount(graph) || b >= NodeCount(graph) || deletedNodes.count(a) || deletedNodes.count(b) ||
        Degree(graph, a) >= 7 || Degree(graph, b) >= 7 ||
        Length(Position(graph, a) - Position(graph, b)) < 0.1f) return false;
    if (a < graph.links.size()) for (u16 id : graph.links[a]) {
        const auto edge = graph.edges[id];
        if (edge[0] == b || edge[1] == b) return removed.erase(id) != 0;
    }
    const auto link=Pair(a,b);
    if(!added.insert(link).second)return false;
    AlignConnection(graph,link);
    return true;
}

void MwCarpEdits::AlignConnection(const MwRoadGraph& graph, Link link) {
    link=Pair(link.first,link.second);if(!HasLink(graph,link))return;
    const auto curve=CurveOf(graph,link);u16 flags=LaneOrientation(graph,link);
    for(unsigned end=0;end<2;++end){
        const auto node=end?link.second:link.first;
        const auto tangent=end?curve.b-curve.d:curve.c-curve.a;
        Vec3 frame{};float score=-1;bool nativeReference=false;
        const auto inspect=[&](Link other,bool native){
            other=Pair(other.first,other.second);
            if(other==link||!HasLink(graph,other))return;
            const auto c=CurveOf(graph,other);const bool second=node==other.second;
            auto reference=second?c.b-c.d:c.c-c.a;
            const float length=Length(reference);if(length<.0001f)return;
            reference=reference*(1/length);
            if(LaneOrientation(graph,other)&(second?0x200:0x400))reference=reference*-1.f;
            const float alignment=std::abs(Dot(reference,tangent));
            if((native&&!nativeReference)||(native==nativeReference&&alignment>score)){
                frame=reference;score=alignment;nativeReference=native;
            }
        };
        if(node<graph.links.size())for(auto edge:graph.links[node]){const auto e=graph.edges[edge];inspect({e[0],e[1]},true);}
        if(!nativeReference)for(auto other:added)if(other.first==node||other.second==node)inspect(other,false);
        if(score<0)continue;
        const u16 bit=end?0x200:0x400;
        if(Dot(frame,tangent)<0)flags|=bit;else flags&=~bit;
    }
    laneOrientations[link]=flags;
}

bool MwCarpEdits::MergeNodes(const MwRoadGraph& graph, u16 source, u16 target, std::wstring& error) {
    error.clear();
    if (source == target || source >= NodeCount(graph) || target >= NodeCount(graph) || deletedNodes.count(source) || deletedNodes.count(target)) {
        error = L"接続する別々の2点を選択してください"; return false;
    }
    struct Incident { Link link; Curve curve; u16 flags; };
    std::vector<Incident> incident;
    const auto collect = [&](Link link) {
        if (link.first != source && link.second != source) return;
        if (HasLink(graph, link)) incident.push_back({link, CurveOf(graph, link), LaneOrientation(graph, link)});
    };
    if (source < graph.links.size()) for (u16 id : graph.links[source]) { const auto e = graph.edges[id]; collect(Pair(e[0], e[1])); }
    for (auto link : added) collect(link);
    std::set<u16> neighbours;
    const auto addNeighbour = [&](Link link) {
        if ((link.first != target && link.second != target) || !HasLink(graph, link)) return;
        const auto node = link.first == target ? link.second : link.first;
        if (node != source) neighbours.insert(node);
    };
    if (target < graph.links.size()) for (u16 id : graph.links[target]) { const auto e = graph.edges[id]; addNeighbour(Pair(e[0],e[1])); }
    for (auto link : added) addNeighbour(link);
    for (const auto& edge : incident) {
        const auto node = edge.link.first == source ? edge.link.second : edge.link.first;
        if (node != target) neighbours.insert(node);
    }
    if (neighbours.size() > 7) { error = L"接続先の接続数がゲーム形式の上限7本を超えます"; return false; }
    auto draft = *this;
    auto splineBindings = draft.splines;
    const auto previouslyDetached = detachedSplines;
    const auto delta = Position(graph, target) - Position(graph, source);
    draft.DeleteNodes(graph, {source});
    for (const auto& edge : incident) {
        const u16 a = edge.link.first == source ? target : edge.link.first;
        const u16 b = edge.link.second == source ? target : edge.link.second;
        if (a == b || draft.HasLink(graph, {a,b})) continue;
        if (!draft.Connect(graph, a, b)) { error = L"統合後の接続を作成できません。点の距離と接続数を確認してください"; return false; }
        const auto c = edge.curve.c + (edge.link.first == source ? delta : Vec3{});
        const auto d = edge.curve.d + (edge.link.second == source ? delta : Vec3{});
        const auto link = Pair(a,b);
        draft.MoveHandle(graph, link, false, a < b ? c : d);
        draft.MoveHandle(graph, link, true, a < b ? d : c);
        if (const auto it=splineCurveDeltas.find(edge.link);it!=splineCurveDeltas.end()) {
            auto corrections=it->second;
            if(a>b)std::swap(corrections[0],corrections[1]);
            draft.controls[link]={(a<b ? c : d)-draft.Position(graph,link.first),
                                  (a<b ? d : c)-draft.Position(graph,link.second)};
            draft.splineCurveDeltas[link]=corrections;
        }
        draft.laneOrientations[link] = a < b ? edge.flags : u16((((edge.flags & 0x200) << 1) | ((edge.flags & 0x400) >> 1)) ^ 0x600);
    }
    *this = std::move(draft);
    for (auto& entry : splineBindings) {
        auto& nodes = entry.second.nodes;
        std::replace(nodes.begin(),nodes.end(),source,target);
        for(size_t i=1;i<nodes.size();) {
            if(nodes[i]==nodes[i-1]) { nodes.erase(nodes.begin()+i);if(!entry.second.parameters.empty())entry.second.parameters.erase(entry.second.parameters.begin()+i); }
            else ++i;
        }
        auto& parameters=entry.second.parameters;
        if(parameters.size()>=2) { const float a=parameters.front(),span=parameters.back()-a;for(auto& t:parameters)t=(t-a)/span; }
        if (nodes.size() >= 2) { splines[entry.first] = std::move(entry.second); if (!previouslyDetached.count(entry.first)) detachedSplines.erase(entry.first); }
    }
    return true;
}

bool MwCarpEdits::Disconnect(const MwRoadGraph& graph, u16 a, u16 b) {
    if (a == b || a >= NodeCount(graph) || b >= NodeCount(graph)) return false;
    for (auto it = splines.begin(); it != splines.end();) {
        bool contains = false;
        const auto& nodes = it->second.nodes;
        for (size_t i = 1; i < nodes.size(); ++i) contains |= Pair(nodes[i-1],nodes[i]) == Pair(a,b);
        if (contains) { detachedSplines.insert(it->first); it = splines.erase(it); } else ++it;
    }
    controls.erase(Pair(a, b));
    splineCurveDeltas.erase(Pair(a, b));
    laneOrientations.erase(Pair(a, b));
    sourceEdges.erase(Pair(a, b));
    if (added.erase(Pair(a, b))) return true;
    if (a < graph.links.size()) for (const auto id : graph.links[a]) {
        const auto edge = graph.edges[id];
        if (!removed.count(id) && (edge[0] == b || edge[1] == b)) return removed.insert(id).second;
    }
    return false;
}

bool MwCarpEdits::HasLink(const MwRoadGraph& graph, Link link) const {
    const auto [a, b] = link;
    if (a == b || a >= NodeCount(graph) || b >= NodeCount(graph) || deletedNodes.count(a) || deletedNodes.count(b)) return false;
    if (added.count(Pair(a, b))) return true;
    if (a < graph.links.size()) for (u16 edge : graph.links[a]) {
        const auto nodes = graph.edges[edge];
        if (!removed.count(edge) && (nodes[0] == b || nodes[1] == b)) return true;
    }
    return false;
}

MwCarpEdits::Curve MwCarpEdits::CurveOf(const MwRoadGraph& graph, Link link) const {
    const auto [a, b] = Pair(link.first, link.second);
    const auto p = Position(graph, a), q = Position(graph, b);
    if (const auto it = controls.find({a, b}); it != controls.end())
        return {p, p + it->second[0], q + it->second[1], q};
    if (a < graph.links.size()) for (u16 edge : graph.links[a]) {
        const auto ends = graph.edges[edge];
        if (ends[0] != b && ends[1] != b) continue;
        const auto& shape = graph.segments[edge];
        const auto first = ends[0] == a ? shape.controlA : shape.controlB;
        const auto second = ends[0] == a ? shape.controlB : shape.controlA;
        return {p, p + (first - graph.nodes[a]), q + (second - graph.nodes[b]), q};
    }
    return {p, p + (q - p) * (1.f / 3), q + (p - q) * (1.f / 3), q};
}

bool MwCarpEdits::MoveHandle(const MwRoadGraph& graph, Link link, bool second, const Vec3& position) {
    link = Pair(link.first, link.second);
    if (!HasLink(graph, link) || !Finite(position)) return false;
    const auto curve = CurveOf(graph, link);
    if (Length(position - (second ? curve.d : curve.c)) < .0001f) return false;
    auto offsets = std::array<Vec3, 2>{curve.c - curve.a, curve.d - curve.b};
    offsets[second ? 1 : 0] = position - (second ? curve.b : curve.a);
    controls[link] = offsets;
    return true;
}

bool MwCarpEdits::SplineNode(u16 node) const {
    for (const auto& entry : splines) if (!detachedSplines.count(entry.first) && std::find(entry.second.nodes.begin(),entry.second.nodes.end(),node) != entry.second.nodes.end()) return true;
    return false;
}

bool MwCarpEdits::SplineLink(Link link) const {
    link = Pair(link.first, link.second);
    for (const auto& [road, binding] : splines) if (!detachedSplines.count(road))
        for (size_t i = 1; i < binding.nodes.size(); ++i)
            if (Pair(binding.nodes[i-1],binding.nodes[i]) == link) return true;
    return false;
}

bool MwCarpEdits::EditHandle(const MwRoadGraph& graph, Link link, bool second, const Vec3& position) {
    link = Pair(link.first, link.second);
    const auto curve = CurveOf(graph, link);
    if (!MoveHandle(graph, link, second, position)) return false;
    if (SplineLink(link)) {
        auto& delta=splineCurveDeltas[link];delta[second ? 1 : 0] += position - (second ? curve.d : curve.c);
        if(Length(delta[0])<.0001f&&Length(delta[1])<.0001f)splineCurveDeltas.erase(link);
    }
    return true;
}

bool MwCarpEdits::MoveLane(const MwRoadGraph& graph, Link link, bool second, u8 lane, const Vec3& position) {
    link = Pair(link.first,link.second);
    const auto node = second ? link.second : link.first;
    auto profile = Profile(graph,node);
    if (!HasLink(graph,link) || lane >= profile.count || !Finite(position)) return false;
    auto original = *this;
    auto& word = profile.lanes[lane];
    const float offset = float(i32(word) >> 18) * (100.f/8191.f);
    const auto findPoint = [&](const MwCarpEdits& edits, Vec3& point) {
        for (const auto& path : edits.LanePaths(graph,link)) if ((second ? path.indexB : path.indexA) == lane) {
            point = second ? path.curve.b : path.curve.a; return true;
        }
        return false;
    };
    Vec3 current, unit;
    if (!findPoint(*this,current)) return false;
    const auto units = i32(word) >> 18;
    const auto probe = units <= 8109 ? units + 82 : units - 82;
    word = (word & 0x3ffffu) | ((u32(probe) & 0x3fffu) << 18);
    original.profiles[node] = profile;
    if (!findPoint(original,unit)) return false;
    const auto axis = (unit-current) * (8191.f/(100.f * float(probe-units)));
    const float length = Dot(axis,axis);
    if (length < .0001f) return false;
    const float desired = offset + Dot(position-current,axis)/length;
    const auto packed = i32(std::round(desired * (8191.f/100.f)));
    if (packed < -8192 || packed > 8191) return false;
    word = (word & 0x3ffffu) | ((u32(packed) & 0x3fffu) << 18);
    profiles[node] = profile;
    if (SplineNode(node)) laneProfileOverrides.insert(node);
    return true;
}

bool MwCarpEdits::DeleteNodes(const MwRoadGraph& graph, const std::set<u16>& nodes) {
    for (auto it = splines.begin(); it != splines.end();) {
        if (std::any_of(it->second.nodes.begin(),it->second.nodes.end(),[&](u16 n) { return nodes.count(n) != 0; })) {
            detachedSplines.insert(it->first); it = splines.erase(it);
        } else ++it;
    }
    bool changed = false;
    for (u16 node : nodes) {
        if (node >= NodeCount(graph) || !deletedNodes.insert(node).second) continue;
        if (node < graph.links.size()) for (u16 edge : graph.links[node]) removed.insert(edge);
        moved.erase(node);
        profiles.erase(node);
        laneProfileOverrides.erase(node);
        changed = true;
    }
    for (auto it = added.begin(); it != added.end();) {
        if (deletedNodes.count(it->first) || deletedNodes.count(it->second)) it = added.erase(it);
        else ++it;
    }
    for (auto it = controls.begin(); it != controls.end();) {
        if (!HasLink(graph, it->first)) it = controls.erase(it);
        else ++it;
    }
    for (auto it = splineCurveDeltas.begin(); it != splineCurveDeltas.end();) {
        if (!HasLink(graph, it->first)) it = splineCurveDeltas.erase(it); else ++it;
    }
    for (auto node : deletedNodes) splineNodeOffsets.erase(node);
    for (auto it = laneOrientations.begin(); it != laneOrientations.end();) {
        if (!HasLink(graph, it->first)) it = laneOrientations.erase(it); else ++it;
    }
    return changed;
}

bool MwCarpEdits::Save(const std::filesystem::path& path, const std::string& identity) const {
    try {
        if (Empty()) {
            std::filesystem::remove(path);
            return true;
        }
        Json positions = Json::array();
        for (const auto& [id, p] : moved) positions.push_back({id, p.x, p.y, p.z});
        Json handles = Json::array();
        for (const auto& [link, offsets] : controls)
            handles.push_back({link.first, link.second, {offsets[0].x, offsets[0].y, offsets[0].z},
                                                      {offsets[1].x, offsets[1].y, offsets[1].z}});
        Json json = {{"schema", 1}, {"world", identity}, {"moved", positions}, {"removed", removed},
                           {"added", added}, {"deletedNodes", deletedNodes}, {"controls", handles}};
        json["splineCurveDeltas"] = Json::array();
        for (const auto& [link, offsets] : splineCurveDeltas)
            json["splineCurveDeltas"].push_back({link.first,link.second,
                {offsets[0].x,offsets[0].y,offsets[0].z},{offsets[1].x,offsets[1].y,offsets[1].z}});
        json["splineNodeOffsets"] = Json::array();
        for (const auto& [node, offset] : splineNodeOffsets)
            json["splineNodeOffsets"].push_back({node,offset.x,offset.y,offset.z});
        json["newNodes"] = Json::array();
        for (const auto& p : newNodes) json["newNodes"].push_back({p.x, p.y, p.z});
        json["profiles"] = Json::array();
        for (const auto& [node, p] : profiles) json["profiles"].push_back({node, p.count, p.divider, p.lanes});
        if (!laneProfileOverrides.empty()) json["laneProfileOverrides"] = laneProfileOverrides;
        json["sourceEdges"] = Json::array();
        for (const auto& [link, source] : sourceEdges) if (added.count(link))
            json["sourceEdges"].push_back({link.first,link.second,source});
        json["laneOrientations"] = Json::array();
        for (const auto& [link, flags] : laneOrientations) json["laneOrientations"].push_back({link.first, link.second, flags});
        json["splineAuto"] = splineAuto;
        json["detachedSplines"] = detachedSplines;
        json["splines"] = Json::array();
        for (const auto& [id,b] : splines) json["splines"].push_back({id,b.roadA,b.roadB,b.nodes,b.laneShift,b.parameters});
        const auto temporary = path.wstring() + L".tmp";
        std::ofstream file(std::filesystem::path(temporary), std::ios::binary | std::ios::trunc);
        file << json.dump(2) << '\n';
        file.close();
        const bool ok = file.good() && ::MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!ok) ::DeleteFileW(temporary.c_str());
        return ok;
    } catch (const std::exception&) {
        return false;
    }
}

bool MwCarpEdits::Load(const std::filesystem::path& path, const std::string& identity, const MwRoadGraph& graph) {
    try {
        if (!std::filesystem::exists(path)) { *this = {}; return true; }
        if (std::filesystem::file_size(path) > 4 * 1024 * 1024) return false;
        std::ifstream file(path, std::ios::binary);
        const auto json = Json::parse(file);
        if (json.at("schema") != 1 || json.at("world") != identity) return false;
        MwCarpEdits draft;
        const auto id = [](const Json& value, size_t limit) {
            const auto n = value.get<i64>();
            Require(value.is_number_integer() && n >= 0 && u64(n) < limit, "Invalid CARP ordinal");
            return u16(n);
        };
        if (json.contains("newNodes")) for (const auto& p : json["newNodes"]) {
            Require(p.is_array() && p.size() == 3 && draft.AddNode(graph, {p[0].get<float>(), p[1].get<float>(), p[2].get<float>()}) != UINT16_MAX,
                    "Invalid new CARP node");
        }
        for (const auto& row : json.at("moved")) {
            Require(row.is_array() && row.size() == 4, "Invalid CARP node edit");
            const auto node = id(row[0], graph.nodes.size());
            Require(!draft.moved.count(node) && draft.Move(graph, node, {row[1].get<float>(), row[2].get<float>(), row[3].get<float>()}),
                    "Invalid CARP node position");
        }
        for (const auto& row : json.at("removed"))
            Require(draft.removed.insert(id(row, graph.edges.size())).second, "Repeated CARP removal");
        for (const auto& row : json.at("added")) {
            Require(row.is_array() && row.size() == 2, "Invalid CARP connection");
            const auto a = id(row[0], draft.NodeCount(graph)), b = id(row[1], draft.NodeCount(graph));
            Require(draft.Connect(graph, a, b) && draft.added.count(Pair(a, b)), "Invalid CARP connection");
        }
        if (json.contains("deletedNodes")) {
            std::set<u16> nodes;
            for (const auto& row : json.at("deletedNodes"))
                Require(nodes.insert(id(row, draft.NodeCount(graph))).second, "Repeated CARP node deletion");
            draft.DeleteNodes(graph, nodes);
        }
        if (json.contains("controls")) for (const auto& row : json.at("controls")) {
            Require(row.is_array() && row.size() == 4, "Invalid CARP curve");
            const auto a = id(row[0], draft.NodeCount(graph)), b = id(row[1], draft.NodeCount(graph));
            const Link link{a, b};
            Require(a < b && draft.HasLink(graph, link) && !draft.controls.count(link), "Invalid CARP curve endpoints");
            std::array<Vec3, 2> handles;
            for (size_t i = 0; i < 2; ++i) {
                const auto& point = row[2 + i];
                Require(point.is_array() && point.size() == 3, "Invalid CARP handle");
                handles[i] = {point[0].get<float>(), point[1].get<float>(), point[2].get<float>()};
                Require(Finite(handles[i]), "Invalid CARP handle position");
            }
            draft.controls[link] = handles;
        }
        if (json.contains("profiles")) for (const auto& row : json["profiles"]) {
            Require(row.is_array() && row.size() == 4, "Invalid CARP lane profile");
            const auto node = id(row[0], draft.NodeCount(graph));
            const auto count = id(row[1], 16), divider = id(row[2], 16);
            Require(divider <= count && !draft.deletedNodes.count(node) && !draft.profiles.count(node), "Invalid CARP lane divider");
            draft.profiles[node] = {row[3].get<std::array<u32, 15>>(), u8(count), u8(divider)};
        }
        if (json.contains("laneProfileOverrides")) for (const auto& row : json["laneProfileOverrides"]) {
            const auto node = id(row, draft.NodeCount(graph));
            Require(draft.profiles.count(node) && draft.laneProfileOverrides.insert(node).second,
                    "Invalid manual CARP lane profile");
        }
        // Connect infers settings for interactive edits; serialized settings
        // are authoritative and must be loaded without duplicate inference.
        draft.laneOrientations.clear();
        if (json.contains("laneOrientations")) for (const auto& row : json["laneOrientations"]) {
            Require(row.is_array() && row.size() == 3, "Invalid CARP lane setting");
            const Link link{id(row[0], draft.NodeCount(graph)), id(row[1], draft.NodeCount(graph))};
            Require(link.first < link.second && draft.HasLink(graph, link), "Invalid CARP lane setting endpoints");
            const auto flags = id(row[2], 0x800);
            Require((flags & ~0x600) == 0 && !draft.laneOrientations.count(link), "Invalid CARP orientation");
            draft.laneOrientations[link] = flags;
        }
        if (json.contains("sourceEdges")) for (const auto& row : json.at("sourceEdges")) {
            Require(row.is_array() && row.size()==3,"Invalid CARP source segment");
            Link link{id(row[0],draft.NodeCount(graph)),id(row[1],draft.NodeCount(graph))};
            Require(draft.added.count(link) && draft.sourceEdges.emplace(link,id(row[2],graph.edges.size())).second,
                    "Invalid CARP source link");
        }
        draft.splineAuto = json.value("splineAuto",true);
        if (json.contains("detachedSplines")) draft.detachedSplines = json["detachedSplines"].get<std::set<u32>>();
        if (json.contains("splines")) for (const auto& row : json["splines"]) {
            Require(row.is_array() && (row.size() == 5 || row.size() == 6),"Invalid spline binding");
            const auto road = row[0].get<u32>();
            SplineBinding b{row[1].get<u32>(),row[2].get<u32>(),row[3].get<std::vector<u16>>(),row[4].get<float>()};
            if(row.size()==6)b.parameters=row[5].get<std::vector<float>>();
            if(!b.parameters.empty()) {
                Require(b.parameters.size()==b.nodes.size()&&b.parameters.front()==0&&b.parameters.back()==1,"Invalid spline parameters");
                for(size_t i=0;i<b.parameters.size();++i)Require(std::isfinite(b.parameters[i])&&(!i||b.parameters[i]>b.parameters[i-1]),"Unordered spline parameters");
            }
            Require(road && b.roadA && b.roadB && b.roadA != b.roadB && b.nodes.size() >= 2 && b.nodes.size() <= 129 &&
                    std::isfinite(b.laneShift) && std::abs(b.laneShift) <= 50 && !draft.splines.count(road),"Invalid spline endpoints");
            for (size_t i = 0; i < b.nodes.size(); ++i) {
                Require(b.nodes[i] < draft.NodeCount(graph) && !draft.deletedNodes.count(b.nodes[i]),"Deleted spline point");
                if (i) Require(draft.HasLink(graph,{b.nodes[i-1],b.nodes[i]}),"Disconnected spline binding");
            }
            draft.splines.emplace(road,std::move(b));
        }
        if (json.contains("splineCurveDeltas")) for (const auto& row : json["splineCurveDeltas"]) {
            Require(row.is_array() && row.size()==4,"Invalid spline curve correction");
            const Link link{id(row[0],draft.NodeCount(graph)),id(row[1],draft.NodeCount(graph))};
            Require(link.first<link.second && draft.HasLink(graph,link) && draft.controls.count(link) &&
                !draft.splineCurveDeltas.count(link),"Invalid spline correction link");
            std::array<Vec3,2> corrections;
            for (size_t i=0;i<2;++i) {
                Require(row[2+i].is_array() && row[2+i].size()==3,"Invalid spline handle correction");
                corrections[i]={row[2+i][0].get<float>(),row[2+i][1].get<float>(),row[2+i][2].get<float>()};
                Require(Finite(corrections[i]),"Nonfinite spline correction");
            }
            draft.splineCurveDeltas[link]=corrections;
        }
        if (json.contains("splineNodeOffsets")) for (const auto& row : json["splineNodeOffsets"]) {
            Require(row.is_array() && row.size()==4,"Invalid spline anchor correction");
            const auto node=id(row[0],draft.NodeCount(graph));
            const Vec3 offset{row[1].get<float>(),row[2].get<float>(),row[3].get<float>()};
            Require(!draft.deletedNodes.count(node) && Finite(offset) && !draft.splineNodeOffsets.count(node),"Invalid spline anchor");
            draft.splineNodeOffsets[node]=offset;
        }
        *this = std::move(draft);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::vector<u8> MwCarpEdits::Export(ByteSpan layout, const MwRoadGraph& graph, std::wstring& error) const {
    try {
        Require(!Empty(), "There are no CARP edits to export");
        ChunkReader reader(layout, 0);
        reader.SetSkipZeroPadding(false);
        Chunk chunk;
        while (reader.Next(chunk) && chunk.id != kCarp) {}
        Require(chunk.id == kCarp, "CARP chunk missing");
        size_t directoryEnd = 0;
        auto tables = ReadTables(chunk.raw, directoryEnd);
        auto& nodes = tables[kNodes].data;
        auto& edges = tables[kEdges].data;
        auto& header = tables[kHeader].data;
        auto& grid = tables[kGrid].data;
        const size_t edgeCount = graph.edges.size(), nodeCount = NodeCount(graph);
        const auto newEdgeCount = edgeCount - removed.size() + added.size();
        const auto newNodeCount = nodeCount - deletedNodes.size();
        Require(nodes.size() == graph.nodes.size() * 32 && edges.size() == edgeCount * 22 && header.size() == 14 && grid.size() == 36 &&
            newNodeCount > 0 && newEdgeCount > 0 && newEdgeCount < 32768 && tables[kRoads].data.size() == size_t(tables[kRoads].count) * 8,
            "Unsupported CARP dimensions");
        for (size_t i = 0; i < newNodes.size(); ++i) {
            const auto at = nodes.size();
            nodes.resize(at + 32, 0);
            const auto p = EditorToMw(newNodes[i]);
            Put(nodes, at, p.x); Put(nodes, at + 4, p.y); Put(nodes, at + 8, p.z);
            Put(nodes, at + 12, u16(graph.nodes.size() + i)); Put(nodes, at + 14, i16(-1));
            for (size_t k = 0; k < 7; ++k) Put(nodes, at + 18 + 2*k, UINT16_MAX);
        }
        for (const auto& [node, profile] : profiles) {
            Require(node < nodeCount && profile.count <= 15 && profile.divider <= profile.count && tables[kProfiles].count < 32767,
                    "Invalid CARP lane profile");
            if (deletedNodes.count(node)) continue;
            const auto at = tables[kProfiles].data.size();
            auto& bytes = tables[kProfiles].data;
            bytes.resize(at + 64, 0xAA);
            Put(bytes, at, profile.count); Put(bytes, at + 1, profile.divider);
            for (size_t lane = 0; lane < 15; ++lane) Put(bytes, at + 4 + lane * 4, profile.lanes[lane]);
            Put(nodes, node * 32 + 14, i16(tables[kProfiles].count++));
        }
        Put(header, 2, u16(nodeCount));
        Put(header, 0, u16(tables[kProfiles].count));
        tables[kNodes].count = u32(nodeCount);

        const auto gridSpan = ByteSpan{grid.data(), grid.size()};
        const auto cellSize = gridSpan.read<float>(16);
        const auto oldRows = gridSpan.read<u32>(24), oldColumns = gridSpan.read<u32>(28);
        auto rows=oldRows, columns=oldColumns;
        auto x0 = gridSpan.read<float>(0), z0 = gridSpan.read<float>(8);
        Require(Finite({x0, z0, cellSize}) && cellSize >= 1 && rows && columns && u64(rows) * columns <= UINT32_MAX,
                "Unsupported CARP cost grid");
        // New districts can extend past any of the four sides. Keep the old
        // cell boundaries; only the sparse keys and the grid origin/width change.
        u32 shiftX=0, shiftZ=0;
        if (!sourceEdges.empty() || (authorDistrict && !added.empty())) {
            Aabb extent;
            auto districtLinks = added;
            if (!authorDistrict) {
                districtLinks.clear();
                for (const auto& [link, edge] : sourceEdges) districtLinks.insert(link);
            }
            for (const auto& link : districtLinks) {
                const auto curve=CurveOf(graph,link);
                for (const auto p:{curve.a,curve.b,curve.c,curve.d}) {
                    Require(Finite(p),"Invalid district road extent");
                    extent.Add(EditorToMw(p));
                }
            }
            const auto expand=[&](float lo,float hi,float& origin,u32& count,u32& shift) {
                const double left=std::max(0.,std::ceil((double(origin)-lo)/cellSize));
                const double last=std::floor((double(hi)-origin)/cellSize)+1.;
                const double total=left+std::max(double(count),last);
                Require(total<=UINT32_MAX,"District exceeds CARP cost grid capacity");
                shift=u32(left);
                origin=float(double(origin)-left*cellSize);
                count=u32(total);
            };
            expand(extent.min.x,extent.max.x,x0,columns,shiftX);
            expand(extent.min.z,extent.max.z,z0,rows,shiftZ);
            Require(u64(rows)*columns<=UINT32_MAX,"District exceeds CARP cost grid capacity");
            Put(grid,0,x0); Put(grid,8,z0);
            Put(grid,24,rows); Put(grid,28,columns);
        }
        const auto cellAt = [&](const Vec3& p) {
            const auto native = EditorToMw(p);
            const double x = std::floor((native.x - double(x0)) / cellSize);
            const double z = std::floor((native.z - double(z0)) / cellSize);
            Require(x >= 0 && z >= 0 && x < columns && z < rows, "Edited CARP segment leaves the cost grid");
            return u32(z) * columns + u32(x);
        };

        struct Cell { Bytes prefix; std::vector<u32> refs; };
        std::map<u32, Cell> cells;
        std::vector<bool> indexed(edgeCount);
        const auto& rawCells = tables[kCells].data;
        const auto raw = ByteSpan{rawCells.data(), rawCells.size()};
        for (size_t at = 0; at < raw.size;) {
            const size_t prefixSize = 20 + 4 * raw.read<u8>(at + 8);
            const auto refs = raw.read<u8>(at + 11);
            const auto oldKey = raw.read<u32>(at + 4);
            Require(at + prefixSize + 4 * refs <= raw.size && !raw.read<u16>(at + 9) && oldKey < oldRows * oldColumns,
                    "Unsupported CARP cost cell");
            const auto key=(oldKey/oldColumns+shiftZ)*columns+(oldKey%oldColumns+shiftX);
            auto [it, inserted] = cells.try_emplace(key);
            Require(inserted, "Repeated CARP cost cell");
            it->second.prefix.assign(raw.data + at, raw.data + at + prefixSize);
            Put(it->second.prefix,4,key);
            for (size_t r = 0; r < refs; ++r) {
                const u32 id = raw.read<u32>(at + prefixSize + 4 * r);
                Require(id < edgeCount, "Invalid CARP cost cell segment");
                indexed[id] = true;
                it->second.refs.push_back(id);
            }
            at += prefixSize + 4 * refs;
        }
        Require(cells.size() == tables[kCells].count, "CARP cost cell count differs");

        for (const auto& [id, position] : moved) {
            const auto p = EditorToMw(position);
            Put(nodes, 32 * id, p.x); Put(nodes, 32 * id + 4, p.y); Put(nodes, 32 * id + 8, p.z);
        }
        Bytes rewritten;
        rewritten.reserve(newEdgeCount * 22);
        std::vector<u16> remap(edgeCount, UINT16_MAX);
        std::vector<std::vector<u16>> adjacency(nodeCount);
        std::map<u16, std::set<u32>> updatedCells;
        const auto writeHandle = [&](size_t at, size_t lengthAt, size_t tangentAt, Vec3 offset) {
            const float length = Length(offset);
            const double packedLength = std::round(double(length) * (65535.0 / 500.0));
            Require(std::isfinite(length) && packedLength <= 65535, "CARP curve handle exceeds 500 metres");
            Put(rewritten, at + lengthAt, u16(packedLength));
            const auto native = length > 1e-6f ? EditorToMw(offset) * (127.0f / length) : Vec3{};
            const std::array<i8, 3> direction{i8(std::round(native.x)), i8(std::round(native.y)), i8(std::round(native.z))};
            for (size_t axis = 0; axis < 3; ++axis) Put(rewritten, at + tangentAt + axis, direction[axis]);
            return MwToEditor({float(direction[0]), float(direction[1]), float(direction[2])}) *
                (float(packedLength) * ((500.f / 65535.f) / 127.f));
        };
        MwDistrictPaths districtPaths;
        std::map<u32,Aabb> generatedCells;
        const auto updateGeometry = [&](size_t offset, u16 id, const Curve& curve, bool index, bool district=false) {
            const float controlLength = Length(curve.c - curve.a) + Length(curve.d - curve.c) + Length(curve.b - curve.d);
            Require(std::isfinite(controlLength) && controlLength <= 3000, "Edited CARP curve is too large");
            const int steps = std::max(8, int(std::ceil(controlLength / 2.0f)));
            auto previous = curve.a;
            float length = 0;
            std::map<u32,Aabb> visited;
            if (index) visited[cellAt(previous)].Add(previous);
            for (int i = 1; i <= steps; ++i) {
                const auto p = curve.At(float(i) / steps);
                length += Length(p - previous);
                if (index) visited[cellAt(p)].Add(p);
                previous = p;
            }
            Put(rewritten, offset + 4, NativeLength(length));
            if (index) {
                auto& registered = updatedCells[id];
                for (const auto& [cell,extent] : visited) {
                    auto it=cells.find(cell);
                    if (district && (it==cells.end() || !it->second.prefix[8])) {
                        generatedCells.try_emplace(cell);
                        auto& c=cells[cell];
                        // CGcn with one native (type,path) pair and its refs.
                        c.prefix.assign(24,0);
                        Put(c.prefix,4,cell);c.prefix[8]=1;
                        for (size_t at : {14,16,18}) Put(c.prefix,at,u16(4));
                        it=cells.find(cell);
                    }
                    if (auto created=generatedCells.find(cell);created!=generatedCells.end())
                        created->second.Add(extent);
                    if (it!=cells.end() && it->second.prefix[8]) registered.insert(cell);
                }
                Require(!registered.empty(), "No existing traffic cost cell covers the edited CARP segment");
            }
        };
        for (size_t i = 0; i < edgeCount; ++i) {
            if (removed.count(u16(i))) continue;
            const auto [a, b] = graph.edges[i];
            const u16 id = u16(rewritten.size() / 22);
            const size_t at = rewritten.size();
            rewritten.insert(rewritten.end(), edges.begin() + i * 22, edges.begin() + (i + 1) * 22);
            remap[i] = id;
            Put(rewritten, at + 8, id);
            const auto link = Pair(a, b);
            if (laneOrientations.count(link)) {
                u16 flags = LaneOrientation(graph, link);
                if (a != link.first) flags = u16((((flags & 0x200) << 1) | ((flags & 0x400) >> 1)) ^ 0x600);
                const auto old = ByteSpan{rewritten.data() + at, 22};
                Put(rewritten, at + 10, u16((old.read<u16>(10) & ~0x600) | flags));
            }
            if (moved.count(a) || moved.count(b) || controls.count(link)) {
                const auto p = Position(graph, a), q = Position(graph, b);
                Require(Length(p - q) > 0.1f, "Edited CARP points overlap");
                auto curve = CurveOf(graph, link);
                if (a != link.first) curve = {curve.b, curve.d, curve.c, curve.a};
                if (controls.count(link)) {
                    // WRoadNav::handle setup at 0x76F140 tests RNsg flag 0x100.
                    const auto row = ByteSpan{rewritten.data() + at, 22};
                    Put(rewritten, at + 10, u16(row.read<u16>(10) | 0x100));
                    curve.c = p + writeHandle(at, 14, 19, curve.c - p);
                    curve.d = q + writeHandle(at, 12, 16, curve.d - q);
                }
                updateGeometry(at, id, curve, indexed[i]);
            }
        }
        for (size_t node = 0; node < graph.nodes.size(); ++node)
            for (const auto id : graph.links[node])
                if (remap[id] != UINT16_MAX) adjacency[node].push_back(remap[id]);

        const auto roadType = ByteSpan{tables[kRoads].data.data(), tables[kRoads].data.size()};
        for (const auto& [a, b] : added) {
            u16 classification = UINT16_MAX, sourceFlags = 0;
            const auto original = sourceEdges.find({a,b});
            const bool inherited = original != sourceEdges.end();
            if (inherited) {
                Require(original->second < graph.edges.size(),"Unknown source road segment");
                const auto source = ByteSpan{edges.data()+size_t(original->second)*22,22};
                classification = source.read<u16>(6);
                // Converted native roads also use unclassified/special values.
                // Preserve the source word verbatim, as for an untouched edge.
                sourceFlags = source.read<u16>(10) & ~0x600;
            }
            for (u16 node : {a, b}) {
                if (inherited || classification != UINT16_MAX) break;
                if (node >= graph.links.size()) continue;
                for (const auto id : graph.links[node]) {
                    const auto old = ByteSpan{edges.data() + 22 * id, 22};
                    const auto candidate = old.read<u16>(6);
                    if (candidate < tables[kRoads].count && roadType.read<u8>(candidate * 8 + 4) == 255) {
                        classification = candidate;
                        break;
                    }
                }
                if (classification != UINT16_MAX) break;
            }
            if (!inherited && classification == UINT16_MAX) for (u16 candidate = 0; candidate < tables[kRoads].count; ++candidate)
                if (roadType.read<u8>(candidate * 8 + 4) == 255) { classification = candidate; break; }
            Require(inherited || classification != UINT16_MAX, "No non-event road classification is available for the new CARP link");
            const auto p = Position(graph, a), q = Position(graph, b);
            const float distance = Length(q - p);
            Require(distance > 0.1f && distance <= 999, "New CARP link must be between 0.1 and 999 metres");
            const auto unit = EditorToMw((q - p) * (127.0f / distance));
            const auto handle = u16(std::round(distance * (65535.f / 500.f) / 3));
            const u16 id = u16(rewritten.size() / 22);
            const size_t at = rewritten.size();
            for (const u16 value : {a, b, u16(0), classification, id, u16(0), handle, handle}) Append(rewritten, value);
            for (const float value : {-unit.x, -unit.y, -unit.z, unit.x, unit.y, unit.z}) Append(rewritten, i8(std::round(value)));
            adjacency[a].push_back(id);
            adjacency[b].push_back(id);
            auto curve = CurveOf(graph, {a, b});
            Put(rewritten, at + 10, u16(sourceFlags | 0x100 | LaneOrientation(graph, {a, b})));
            curve.c = p + writeHandle(at, 14, 19, curve.c - p);
            curve.d = q + writeHandle(at, 12, 16, curve.d - q);
            updateGeometry(at, id, curve, authorDistrict || !inherited || indexed[original->second], authorDistrict || inherited);
        }
        for (size_t i = 0; i < nodeCount; ++i) {
            const auto& links = adjacency[i];
            Require(links.size() <= 7, "CARP node exceeds seven connections");
            if (i < graph.links.size() && links == graph.links[i]) continue;
            Put(nodes, i * 32 + 16, u8(links.size()));
            for (size_t k = 0; k < 7; ++k) Put(nodes, i * 32 + 18 + 2 * k, k < links.size() ? links[k] : u16(65535));
        }
        if (!deletedNodes.empty()) {
            std::vector<u16> nodeRemap(nodeCount, UINT16_MAX);
            Bytes compact;
            compact.reserve(newNodeCount * 32);
            for (size_t i = 0; i < nodeCount; ++i) {
                if (deletedNodes.count(u16(i))) continue;
                const auto at = compact.size();
                nodeRemap[i] = u16(at / 32);
                compact.insert(compact.end(), nodes.begin() + i * 32, nodes.begin() + (i + 1) * 32);
                Put(compact, at + 12, nodeRemap[i]);
            }
            for (size_t at = 0; at < rewritten.size(); at += 22) {
                const auto old = ByteSpan{rewritten.data() + at, 22};
                const auto a = nodeRemap[old.read<u16>(0)], b = nodeRemap[old.read<u16>(2)];
                Require(a != UINT16_MAX && b != UINT16_MAX, "Deleted CARP node still has connections");
                Put(rewritten, at, a); Put(rewritten, at + 2, b);
            }
            nodes = std::move(compact);
            tables[kNodes].count = u32(newNodeCount);
            Put(header, 2, u16(newNodeCount));
        }
        for (auto& [key, cell] : cells) {
            std::vector<u32> refs;
            for (const auto old : cell.refs) {
                const auto id = remap[old];
                if (id != UINT16_MAX && !updatedCells.count(id)) refs.push_back(id);
            }
            cell.refs = std::move(refs);
        }
        for (const auto& [id, visited] : updatedCells)
            for (u32 key : visited) cells.at(key).refs.push_back(id);
        if (!generatedCells.empty()) {
            const auto available = districtPaths.Available(layout);
            Require(available > 0, "No native path region IDs remain for this district");
            // Keep the original tiles where possible. Larger regions share the
            // same native ID across their occupied cells, without changing cell refs.
            u64 tileSize = 4;
            using Tile = std::pair<u32,u32>;
            std::map<Tile,u16> tiles;
            const auto tileOf = [&](u32 cell) -> Tile {
                return {u32((cell / columns) / tileSize), u32((cell % columns) / tileSize)};
            };
            for (;;) {
                tiles.clear();
                for (const auto& [cell,extent] : generatedCells) tiles.try_emplace(tileOf(cell),0);
                if (tiles.size() <= available) break;
                tileSize *= 2;
            }
            for (auto& [tile,id] : tiles) id = districtPaths.Allocate(layout);
            for (const auto& [cell,extent] : generatedCells) {
                const auto id = tiles.at(tileOf(cell));
                Put(cells.at(cell).prefix,22,id);
                districtPaths.Include(id,extent);
            }
        }
        tables[kCells].count=u32(cells.size());
        auto& cellBytes = tables[kCells].data;
        cellBytes.clear();
        for (auto& [key, cell] : cells) {
            Require(cell.refs.size() <= 255, "CARP cost cell exceeds its segment capacity");
            cell.prefix[11] = u8(cell.refs.size());
            cellBytes.insert(cellBytes.end(), cell.prefix.begin(), cell.prefix.end());
            for (u32 id : cell.refs) Append(cellBytes, id);
        }
        edges = std::move(rewritten);
        tables[kEdges].count = u32(newEdgeCount);
        Put(header, 4, u16(newEdgeCount));

        Bytes carp(chunk.raw.data, chunk.raw.data + directoryEnd);
        for (const auto& table : tables) {
            carp.resize(carp.size() + ((8 - carp.size()) & 15));
            Require(table.data.size() < (1u << 24), "CARP table exceeds the native size field");
            Put(carp, table.row + 4, u32(table.data.size() << 8) | 2);
            Put(carp, table.row + 8, table.count);
            Put(carp, table.row + 12, u32(carp.size() - table.row));
            carp.insert(carp.end(), table.data.begin(), table.data.end());
        }
        carp.resize(carp.size() + ((chunk.raw.size - carp.size()) & 127));
        Bytes output(layout.data, layout.data + chunk.headerOffset + 4);
        Append(output, u32(carp.size()));
        output.insert(output.end(), carp.begin(), carp.end());
        output.insert(output.end(), layout.data + chunk.headerOffset + 8 + chunk.raw.size, layout.data + layout.size);
        districtPaths.Apply(output);
        MwRoadGraph verified;
        Require(verified.Parse({output.data(), output.size()}) && verified.nodes.size() == newNodeCount &&
            verified.edges.size() == newEdgeCount, "Edited CARP failed the layout readback");
        return output;
    } catch (const std::exception& failure) {
        const std::string message = failure.what();
        if (message == "No existing traffic cost cell covers the edited CARP segment")
            error = L"既存の交通領域がない区間を含むため書き出せません。Splineと車線の編集は保存できますが、この場所の交通領域の新設には未対応です。";
        else error.assign(message.begin(), message.end());
        return {};
    }
}

bool MwCarpEdits::ExportFile(ByteSpan layout, const MwRoadGraph& graph, const std::filesystem::path& path,
                           std::wstring& error) const {
    const auto output = Export(layout, graph, error);
    if (output.empty()) return false;
    const auto temporary = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    const auto file = ::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool ok = file != INVALID_HANDLE_VALUE && output.size() <= MAXDWORD &&
        ::WriteFile(file, output.data(), DWORD(output.size()), &written, nullptr) && written == output.size() &&
        ::FlushFileBuffers(file);
    if (file != INVALID_HANDLE_VALUE) ::CloseHandle(file);
    if (ok && ::MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    if (file != INVALID_HANDLE_VALUE) ::DeleteFileW(temporary.c_str());
    error = L"CARP の書き出しに失敗しました。出力先と書き込み権限を確認してください。";
    return false;
}

} // namespace nfs
