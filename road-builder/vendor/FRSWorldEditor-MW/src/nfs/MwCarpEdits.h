#pragma once

#include "nfs/MwWorld.h"

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace nfs {

struct MwCarpEdits {
    using Link = std::pair<u16, u16>;
    struct Curve {
        Vec3 a, c, d, b;
        Vec3 At(float t) const {
            const float s = 1 - t;
            return a * (s * s * s) + c * (3 * s * s * t) + d * (3 * s * t * t) + b * (t * t * t);
        }
    };

    std::map<u16, Vec3> moved;
    std::set<u16> removed;
    std::set<Link> added;
    std::set<u16> deletedNodes;
    // Handle offsets from the corresponding endpoint, ordered by node ID.
    std::map<Link, std::array<Vec3, 2>> controls;
    // User corrections to generated spline tangents, in editor metres.
    std::map<Link, std::array<Vec3, 2>> splineCurveDeltas;
    // A split of a corrected curve creates a locked point off the source
    // centreline. Keep that anchor correction when the road is resynchronised.
    std::map<u16, Vec3> splineNodeOffsets;
    std::vector<Vec3> newNodes;
    std::map<u16, MwRoadGraph::LaneProfile> profiles;
    // A manual profile at a generated CARP point takes precedence on sync.
    std::set<u16> laneProfileOverrides;
    std::map<Link, u16> laneOrientations;
    // Native segment supplying road classification and non-directional flags.
    std::map<Link, u16> sourceEdges;
    struct SplineBinding {
        u32 roadA = 0, roadB = 0;
        std::vector<u16> nodes;
        float laneShift = 0;
        std::vector<float> parameters;
    };
    std::map<u32, SplineBinding> splines;
    std::set<u32> detachedSplines;
    bool splineAuto = true;
    bool authorDistrict = false; // Reuse native district cell allocation for new authored links.

    bool Empty() const { return moved.empty() && removed.empty() && added.empty() && deletedNodes.empty() && controls.empty() &&
                                newNodes.empty() && profiles.empty() && laneOrientations.empty() && splines.empty() && detachedSplines.empty() &&
                                splineCurveDeltas.empty() && splineNodeOffsets.empty() && splineAuto; }
    size_t NodeCount(const MwRoadGraph& graph) const { return graph.nodes.size() + newNodes.size(); }
    u16 AddNode(const MwRoadGraph& graph, const Vec3& position, u16 copyProfileFrom = UINT16_MAX);
    u16 Split(const MwRoadGraph& graph, Link link, float parameter = .5f);
    bool AddBranch(const MwRoadGraph& graph, Link origin, const Vec3& position, u16 target,
                   u16& junction, u16& endpoint, std::wstring& error);
    u16 Extend(const MwRoadGraph& graph, u16 node, float distance = 30.f);
    MwRoadGraph::LaneProfile Profile(const MwRoadGraph& graph, u16 node) const;
    struct LaneSection {
        int forward = 0, backward = 0;
        float width = 4.f, shift = 0.f, median = 0.f;
        bool traffic = false;
    };
    enum LaneField : unsigned { Forward = 1, Backward = 2, Width = 4, Shift = 8, Traffic = 16, Median = 32 };
    LaneSection LaneSectionOf(const MwRoadGraph& graph, u16 node, bool flipped) const;
    bool SetLaneSection(const MwRoadGraph& graph, u16 node, bool flipped, const LaneSection& section, unsigned fields);
    float CurveLength(const MwRoadGraph& graph, Link link) const;
    std::optional<Link> SetLaneTaper(const MwRoadGraph& graph, Link link, float metres);
    u16 LaneOrientation(const MwRoadGraph& graph, Link link) const;
    bool SetOneWay(const MwRoadGraph& graph, Link link, bool forward);
    // Toggle native general-traffic lane kinds (1 <-> 0), retaining geometry.
    bool SetTraffic(const MwRoadGraph& graph, Link link, bool enabled);
    struct LanePath { Curve curve; bool forward; u8 indexA, indexB; float widthA, widthB; };
    std::vector<LanePath> LanePaths(const MwRoadGraph& graph, Link link) const;
    Vec3 Position(const MwRoadGraph& graph, u16 node) const;
    bool Move(const MwRoadGraph& graph, u16 node, const Vec3& position);
    bool SetElevation(const MwRoadGraph& graph, u16 node, float height);
    bool Connect(const MwRoadGraph& graph, u16 a, u16 b);
    void AlignConnection(const MwRoadGraph& graph, Link link);
    bool MergeNodes(const MwRoadGraph& graph, u16 source, u16 target, std::wstring& error);
    bool Disconnect(const MwRoadGraph& graph, u16 a, u16 b);
    bool HasLink(const MwRoadGraph& graph, Link link) const;
    Curve CurveOf(const MwRoadGraph& graph, Link link) const;
    bool MoveHandle(const MwRoadGraph& graph, Link link, bool second, const Vec3& position);
    bool EditHandle(const MwRoadGraph& graph, Link link, bool second, const Vec3& position);
    bool SplineLink(Link link) const;
    bool MoveLane(const MwRoadGraph& graph, Link link, bool second, u8 lane, const Vec3& position);
    bool SplineNode(u16 node) const;
    bool DeleteNodes(const MwRoadGraph& graph, const std::set<u16>& nodes);
    size_t Degree(const MwRoadGraph& graph, u16 node) const;
    bool Save(const std::filesystem::path& path, const std::string& identity) const;
    bool Load(const std::filesystem::path& path, const std::string& identity, const MwRoadGraph& graph);

    // Returns an empty vector and a message if the source layout or proposed
    // changes cannot be represented in the native road tables and cost grid.
    std::vector<u8> Export(ByteSpan layout, const MwRoadGraph& graph, std::wstring& error) const;
    bool ExportFile(ByteSpan layout, const MwRoadGraph& graph, const std::filesystem::path& path,
                    std::wstring& error) const;
};

} // namespace nfs
