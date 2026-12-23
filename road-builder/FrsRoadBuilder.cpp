#include "roads/RoadNetwork.h"
#include "io/CollisionAuthoring.inl"
#include "roads/MwCarpSpline.h"
#include <fstream>
#include <windows.h>
#include "core/Log.h"
#include "json/json.hpp"

#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>

using Json = nlohmann::json;

namespace Log {
bool Enabled() { return false; }
void Write(Level, const char*, ...) {}
}

namespace {
using namespace roads;
#include "roads/MwRoadCollision.inl"

Vec3 Point(const Json& point) {
    const Vec3 result{point.at(0).get<float>(), -point.at(2).get<float>(), point.at(1).get<float>()};
    if (!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z))
        throw std::invalid_argument("Invalid road point");
    return result;
}

void SetHandle(roads::Segment& segment, const Vec3& point, const Vec3& origin, bool end) {
    const Vec3 offset = point - origin;
    const float length = std::hypot(offset.x, offset.y);
    (end ? segment.handleB : segment.handleA) = std::max(length, 0.000001f);
    (end ? segment.directionB : segment.directionA) = Degrees(std::atan2(offset.y, offset.x));
    (end ? segment.liftSetB : segment.liftSetA) = true;
    (end ? segment.liftB : segment.liftA) = offset.z;
}

void SetSection(roads::Segment& segment, const Json& data, bool end) {
    const int backward = data.at("backward").get<int>();
    const int forward = data.at("forward").get<int>();
    const float width = data.at("width").get<float>();
    if (backward < 0 || forward < 0 || forward + backward < 1 || forward + backward > 32 ||
        !std::isfinite(width) || width <= 0 || width > 1600) {
        throw std::invalid_argument("Invalid road cross-section");
    }
    (end ? segment.backwardB : segment.backwardA) = backward;
    (end ? segment.forwardB : segment.forwardA) = forward;
    (end ? segment.widthB : segment.widthA) = width;
}

Json BuildContact(const Json& request) {
    const auto& source = request.at("points");
    if (!source.is_array() || source.size() > 64) throw std::invalid_argument("Invalid contact points");
    std::vector<Vec3> points;
    for (const auto& value : source) points.push_back(Point(value));
    std::vector<nfs::CollisionPolygon> polygons;
    const auto kind = request.at("contact").get<std::string>();
    if (kind == "wall") {
        collision::WallOptions options;
        options.kind = collision::WallKind::Vertical;
        options.height = request.at("height").get<float>();
        options.bothSides = request.at("twoSided").get<bool>();
        if (!std::isfinite(options.height)) throw std::invalid_argument("Invalid wall height");
        collision::AppendWall(points, options, polygons);
    } else if (kind == "strip") {
        std::vector<Vec3> left, right;
        if (points.size() >= 4 && points.size() % 2 == 0) {
            for (size_t index = 0; index < points.size(); index += 2) {
                left.push_back(points[index]);
                right.push_back(points[index + 1]);
            }
            collision::AppendStrip(left, right, 0, polygons);
        }
    } else if (kind == "floor") {
        collision::AppendGround(points, 0, polygons);
    } else {
        throw std::invalid_argument("Unknown contact tool");
    }
    Json triangles = Json::array();
    for (const auto& polygon : polygons) {
        for (int index : {0, 1, 2}) {
            const auto& p = polygon.corners[index];
            triangles.push_back({p.x, p.z, -p.y});
        }
        if (polygon.quad) {
            for (int index : {0, 2, 3}) {
                const auto& p = polygon.corners[index];
                triangles.push_back({p.x, p.z, -p.y});
            }
        }
    }
    return {{"triangles", std::move(triangles)}};
}

std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(count, '\0');
    if (count) WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), result.data(), count, nullptr, nullptr);
    return result;
}

Json ExportCarp(const Network& network, const Json& spec) {
    const auto input = std::filesystem::u8path(spec.at("input").get<std::string>());
    const auto output = std::filesystem::u8path(spec.at("output").get<std::string>());
    const auto size = std::filesystem::file_size(input);
    if (!size || size > 32 * 1024 * 1024) throw std::invalid_argument("Invalid MW layout size");
    std::vector<u8> bytes(size);
    std::ifstream stream(input, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
        throw std::runtime_error("Unable to read MW layout");
    const ByteSpan layout{bytes.data(), bytes.size()};
    nfs::MwRoadGraph graph;
    if (!graph.Parse(layout)) throw std::invalid_argument("MW CARP is missing from the selected layout");
    nfs::MwCarpEdits edits;
    edits.authorDistrict = true;
    std::wstring error;
    if (!SyncMwCarpSplines(network, graph, edits, true, error))
        throw std::runtime_error(Utf8(error));
    if (!edits.ExportFile(layout, graph, output, error))
        throw std::runtime_error(Utf8(error));
    return {{"splineBindings", edits.splines.size()}, {"nodesAdded", edits.newNodes.size()}, {"linksAdded", edits.added.size()}};
}

Json Build(const Json& request) {
    if (request.contains("contact")) return BuildContact(request);
    roads::Network network;
    std::vector<u32> nodes;
    std::map<u32, size_t> roadOwners, nodeOwners;
    std::map<u32, float> textureOffsets;
    for (const auto& data : request.at("nodes")) {
        const auto id = network.AddNode(Point(data.at("position")));
        auto& node = *network.FindNode(id);
        node.crosswalks = data.value("crosswalk", false);
        node.stopLine = data.value("stopLine", false);
        node.turnArrows = data.value("turnArrows", false);
        node.junctionExtraWidth = std::clamp(data.value("radius", 0.f), 0.f, 24.f);
        node.junctionStyle = std::clamp(data.value("junctionStyle", 0), 0, 2);
        node.junctionLength = std::clamp(data.value("junctionLength", 60.f), 5.f, 200.f);
        nodeOwners.emplace(id, nodes.size());
        nodes.push_back(id);
    }
    for (const auto& data : request.at("roads")) {
        roads::RoadProfile profile;
        profile.laneCentre = "ZL_LANE_CENTRE";
        profile.laneInner = "ZL_LANE_INNER";
        profile.textureLength = std::clamp(data.value("textureLength", 32.0f), .01f, 2000.f);
        profile.sidewalkTexture = "ZL_WALK";
        profile.sidewalkWidth = data.value("sidewalk", 0.f);
        profile.sidewalkHeight = .1f;
        profile.wallTexture = "ZL_WALL";
        profile.wallLeft = profile.wallRight = data.value("wall", false);
        profile.wallHeight = data.value("wallHeight", 2.6f);
        profile.bridge = data.value("bridge", false);
        profile.deckTexture = "ZL_BRIDGE";
        profile.deckThickness = data.value("deckThickness", .75f);
        profile.pillarsEnabled = profile.bridge && data.value("pillars", true);
        profile.pillarTexture = "ZL_BRIDGE";
        profile.pillarSpacing = 22.f;
        profile.pillarShape = data.value("pillarShape", 0);
        profile.deckStyle = data.value("deckStyle", 0);
        profile.traffic = data.value("traffic", true);
        profile.tunnelStyle = data.value("tunnelStyle", 0);
        profile.tunnelClearance = data.value("clearance", 5.2f);
        profile.tunnelRoofTexture = "ZL_TUNNEL";
        const auto a = nodes.at(data.at("a").get<size_t>());
        const auto b = nodes.at(data.at("b").get<size_t>());
        auto* segment = network.AddSegment(a, b, profile);
        if (!segment) throw std::invalid_argument("Duplicate or invalid road segment");
        roadOwners.emplace(segment->id, data.at("owner").get<size_t>());
        textureOffsets.emplace(segment->id, data.value("textureOffset", 0.f));
        SetHandle(*segment, Point(data.at("c1")), network.FindNode(a)->position, false);
        SetHandle(*segment, Point(data.at("c2")), network.FindNode(b)->position, true);
        SetSection(*segment, data.at("start"), false);
        SetSection(*segment, data.at("end"), true);
        for (unsigned end : {0u, 1u}) {
            const auto config = data.value(end ? "junctionB" : "junctionA", Json::object());
            segment->branchArms[end] = static_cast<BranchArm>(std::clamp(config.value("branchArm", 0), 0, 4));
            if(config.contains("crosswalk")) segment->approachCrosswalk[end] = config.at("crosswalk").get<bool>();
            if(config.contains("stopLine")) segment->approachStopLine[end] = config.at("stopLine").get<bool>();
            const int turns = config.value("turns", 0);
            if (turns) segment->laneTurns[end].fill(turns);
        }
        if (segment->MaxForward() + segment->MaxBackward() > 32)
            throw std::invalid_argument("Road has more than 32 lane slots");
        // Junction and merge code also reads the default segment profile.
        segment->profile.lanesForward = segment->MaxForward();
        segment->profile.lanesBackward = segment->MaxBackward();
        segment->profile.laneWidth = segment->LaneWidthAt(.5f);
    }
    if (request.contains("carp")) return ExportCarp(network, request.at("carp"));
    Json result = Json::array(), contacts = Json::array();
    const bool exportContacts = request.value("exportContacts", false);
    std::vector<Vec3> ground;
    for (const auto& point : request.value("pierGround", Json::array())) ground.push_back(Point(point));
    network.SetGroundQuery([&ground](float x, float y, float top, float& height) {
        float best = 144.f;
        bool found = false;
        for (const auto& sample : ground) {
            const auto distance = (sample.x-x)*(sample.x-x) + (sample.y-y)*(sample.y-y);
            if (sample.z > top || distance >= best) continue;
            best = distance;
            height = sample.z;
            found = true;
        }
        return found;
    });
    std::map<u32, std::vector<roads::Network::RoadFrame>> frames;
    for (const auto& piece : network.BuildMesh(nullptr, &frames)) {
        if (exportContacts) AddCollision(contacts, piece);
        Json groups = Json::array();
        for (const auto& group : piece.groups) {
            if (group.indices.empty()) continue;
            std::vector<float> vertices;
            vertices.reserve(group.vertices.size() * 8);
            for (const auto& vertex : group.vertices) {
                const auto& p = vertex.position;
                const auto& n = vertex.normal;
                vertices.insert(vertices.end(), {p.x, p.z, -p.y, n.x, n.z, -n.y, vertex.uv.x, vertex.uv.y});
            }
            groups.push_back({{"texture", group.texture}, {"vertices", std::move(vertices)}, {"indices", group.indices}});
        }
        if (groups.empty()) continue;
        Json record = {{"name", piece.name}, {"groups", std::move(groups)}};
        if (roadOwners.contains(piece.segment)) {
            record["road"] = roadOwners.at(piece.segment);
            record["textureOffset"] = textureOffsets.at(piece.segment);
        }
        if (nodeOwners.contains(piece.node)) record["node"] = nodeOwners.at(piece.node);
        if (record.contains("road") || record.contains("node")) result.push_back(std::move(record));
    }
    Json rows = Json::array();
    for (const auto& [segment, stations] : frames) {
        Json samples = Json::array();
        for (const auto& [point, right, extent, bank] : stations)
            samples.push_back({point.x, point.z, -point.y, right.x, -right.y, extent, bank});
        rows.push_back({{"road", roadOwners.at(segment)}, {"samples", std::move(samples)}});
    }
    return {{"pieces", std::move(result)}, {"frames", std::move(rows)}, {"contacts", std::move(contacts)}};
}
}

extern "C" __declspec(dllexport) char* __cdecl ZlBuildFrsRoads(const char* input) {
    std::string output;
    try {
        output = Build(Json::parse(input)).dump();
    } catch (const std::exception& error) {
        output = Json{{"error", error.what()}}.dump(-1, ' ', false, Json::error_handler_t::replace);
    }
    auto* bytes = static_cast<char*>(std::malloc(output.size() + 1));
    if (bytes) std::memcpy(bytes, output.c_str(), output.size() + 1);
    return bytes;
}

extern "C" __declspec(dllexport) void __cdecl ZlFreeFrsRoads(char* output) { std::free(output); }
