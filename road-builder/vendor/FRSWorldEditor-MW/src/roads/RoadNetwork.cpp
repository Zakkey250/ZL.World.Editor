#include "roads/RoadNetwork.h"
#include "roads/GuideSignLegend.h"
#include <iomanip>
#include <atomic>

#include "core/Log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

namespace roads {

void Network::SetDirty() {
    // Restoring a drag/undo snapshot must not reuse a mesh cache generation.
    static std::atomic<u64> serial{0};
    dirty_=true; revision_=++serial;
}

namespace {

// Spacing of the cross-sections along a road, and the length of road one
// baked piece holds. Short pieces keep each in the section it stands over,
// which is the section the game streams in around it.
constexpr float kSampleStep  = 2.0f;
constexpr float kPieceLength = 96.0f;
// A fillet between two roads at a junction, in this many straight parts.
constexpr int kFilletSteps = 10;
constexpr float kJunctionTile = 16.0f;   // world units one repeat of the junction texture covers

Vec3 Horizontal(const Vec3& v) { return { v.x, v.y, 0.0f }; }

Vec3 HorizontalDirection(const Vec3& v, const Vec3& fallback = { 1.0f, 0.0f, 0.0f }) {
    const Vec3 h = Horizontal(v);
    const float length = Length(h);
    return length > 1e-5f ? h * (1.0f / length) : fallback;
}

// To the right of a horizontal direction, seen from above (Z up).
Vec3 RightOf(const Vec3& forward) { return { forward.y, -forward.x, 0.0f }; }

u32 Grey(float lighting) {
    const int level = std::clamp((int)std::lround(lighting * 255.0f), 0, 255);
    return 0xFF000000u | ((u32)level << 16) | ((u32)level << 8) | (u32)level;
}

Vec2 RotatedUv(Vec2 uv, int quarterTurns) {
    switch (quarterTurns) {
    case 1: return {-uv.y, uv.x};
    case 2: return {-uv.x, -uv.y};
    case 3: return {uv.y, -uv.x};
    default: return uv;
    }
}

// Adds the quad a0-b0-b1-a1 as two triangles facing `facing`: the winding is
// chosen so the face's normal points that way.
void AddQuad(MeshGroup& group, const MeshVertex& a0, const MeshVertex& b0, const MeshVertex& b1,
             const MeshVertex& a1, const Vec3& facing, int quarterTurns = 0) {
    const u32 base = (u32)group.vertices.size();
    group.vertices.push_back(a0);
    group.vertices.push_back(b0);
    group.vertices.push_back(b1);
    group.vertices.push_back(a1);
    if (quarterTurns) {
        for (size_t i = base; i < group.vertices.size(); ++i)
            group.vertices[i].uv = RotatedUv(group.vertices[i].uv, quarterTurns);
    }
    const Vec3 normal = Cross(b0.position - a0.position, a1.position - a0.position);
    const Vec3 diagonal = Cross(b1.position - a0.position, a1.position - b0.position);
    const float sense = Dot(Length(normal) > 1e-8f ? normal : diagonal, facing);
    const auto triangle=[&](u32 a,u32 b,u32 c) {
        if(Length(Cross(group.vertices[base+b].position-group.vertices[base+a].position,
                        group.vertices[base+c].position-group.vertices[base+a].position))<1e-8f)return;
        for(u32 i:{a,b,c})group.indices.push_back(base+i);
    };
    if(sense>=0) {triangle(0,1,2);triangle(0,2,3);}else {triangle(0,2,1);triangle(0,3,2);}
}

MeshVertex Vertex(const Vec3& position, const Vec3& normal, float u, float v, u32 color) {
    MeshVertex out;
    out.position = position;
    out.normal = normal;
    out.uv = { u, v };
    out.color = color;
    return out;
}

// The first quad follows the inside face. Offsets at shared stations keep the
// shell continuous when the spline changes heading or cross slope.
void WallShell(MeshGroup& group, MeshPiece& piece, const std::array<Vec3,4>& inner,
               Vec3 outsideA, Vec3 outsideB, Vec3 inward, float thickness, float v0, float v1,
               u32 color, int turns, bool capStart, bool capEnd, bool tunnel = false) {
    auto face = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n, float width, float t0, float t1, bool physical) {
        auto first = group.indices.size();
        AddQuad(group, Vertex(a,n,0,t0,color), Vertex(b,n,width,t0,color),
                Vertex(c,n,width,t1,color), Vertex(d,n,0,t1,color),n,turns);
        if (physical) for (auto i=first; i<group.indices.size(); i+=3)
            piece.overhead.push_back({group.vertices[group.indices[i]].position,
                                      group.vertices[group.indices[i+1]].position,
                                      group.vertices[group.indices[i+2]].position});
    };
    const auto [a,b,c,d] = inner;
    float heightUV = tunnel ? Length(b-a)/8.f : 1.f;
    face(a,b,c,d,inward,heightUV,v0,v1,tunnel || thickness>0);
    if (thickness<=0.f) {
        if (!tunnel) face(a,b,c,d,inward*-1.f,heightUV,v0,v1,false);
        return;
    }
    const Vec3 da=outsideA*thickness, db=outsideB*thickness;
    const Vec3 A=a+da, B=b+da, C=c+db, D=d+db;
    face(A,B,C,D,inward*-1.f,heightUV,v0,v1,true);
    const float edgeUV = thickness/std::max(.01f,Length(b-a))*heightUV;
    face(b,B,C,c,{0,0,1},edgeUV,v0,v1,true);
    face(a,A,D,d,{0,0,-1},edgeUV,v0,v1,true);
    if(capStart) face(a,b,B,A,Normalize(a-d),heightUV,0,edgeUV,true);
    if(capEnd) face(d,c,C,D,Normalize(d-a),heightUV,0,edgeUV,true);
}

// Assemble enabled boundaries into runs so adjacent walls share end sections.
void DirtWalls(const DirtArea& area,const DirtBoundary& shape,std::vector<MeshPiece>& pieces) {
    struct Boundary {const std::vector<Vec3>* points;bool enabled;};
    std::vector<Boundary> paths;
    for (size_t i=0;i<area.sides.size();++i) {
        paths.push_back({&shape.edges[i],area.sides[i].edgeWall});
        if (!shape.links[i].empty()) paths.push_back({&shape.links[i],area.sides[i].linkWall});
    }
    auto start=std::find_if(paths.begin(),paths.end(),[](const auto& p){return !p.enabled;});
    if (start!=paths.end()) std::rotate(paths.begin(),start,paths.end());
    const bool loop=std::all_of(paths.begin(),paths.end(),[](const auto& p){return p.enabled;});
    std::vector<Vec3> run;
    size_t part=0;
    const auto emit=[&] {
        if (run.size()<2) {run.clear();return;}
        if (loop && Length(run.back()-run.front())>.001f) run.push_back(run.front());
        const size_t last=run.size()-1;
        const auto normal=[&](size_t i) {
            const auto prev=i ? i-1 : loop ? last-1 : 0;
            const auto next=i<last ? i+1 : loop ? 1 : last;
            const auto d=Normalize(run[i]-run[prev])+Normalize(run[next]-run[i]);
            return Normalize(Vec3{-d.y,d.x,0});
        };
        float distance=0;
        for (size_t first=0;first<last;first+=1800) {
            MeshPiece piece;piece.dirtArea=area.id;piece.name="ROAD_BOUNDARY_"+std::to_string(area.id)+"_"+std::to_string(part++);
            auto& group=piece.Group(area.wallTexture);
            for (size_t i=first;i<std::min(last,first+1800);++i) {
                const auto na=normal(i),nb=normal(i+1),up=Vec3{0,0,area.wallHeight};
                const auto a=run[i]-na*(.5f*area.wallThickness),b=run[i+1]-nb*(.5f*area.wallThickness);
                const float next=distance+Length(run[i+1]-run[i]);
                WallShell(group,piece,{a,a+up,b+up,b},na,nb,-Normalize(na+nb),area.wallThickness,
                          distance/8,next/8,Grey(.5f),0,!loop && i==0,!loop && i+1==last);
                distance=next;
            }
            pieces.push_back(std::move(piece));
        }
        run.clear();
    };
    for (const auto& path:paths) {
        if (!path.enabled) {emit();continue;}
        for (const auto& p:*path.points) if (run.empty() || Length(run.back()-p)>.001f) run.push_back(p);
    }
    emit();
}

// One cross-section of a road: where it is and which way it runs.
struct Station {
    Vec3  point;
    Vec3  forward;     // horizontal, unit
    Vec3  right;       // horizontal, unit
    float distance = 0.0f;
    float t = 0.0f;    // on the curve
    float bank = 0.0f; // radians, the right edge up
    float roadV=0, wallV=0, deckV=0;
    float deckBevel=0, deckDepth=0;
    bool reverseUv=false;
    int openSides=0; // inner shoulders suppressed on the span after this row
    float widthScale = 1.0f;
    float medianBase=0, medianLeft=0, medianWidth=0;
    bool customSection=false;
    float walkScale=1, tunnelScale=1;
    std::array<float,34> sectionFrom{},sectionTo{};int sectionPoints=0;

    float Across(float lateral, float half) const {
        const float road = std::clamp(lateral, -half, half);
        if(customSection) {
            if(sectionPoints>=2) {
                float x=sectionTo[sectionPoints-1];
                for(int i=1;i<sectionPoints;++i)if(sectionFrom[i]-sectionFrom[i-1]>.0001f && road<=sectionFrom[i]+.0001f) {
                    const float t=std::clamp((road-sectionFrom[i-1])/(sectionFrom[i]-sectionFrom[i-1]),0.f,1.f);
                    x=sectionTo[i-1]+(sectionTo[i]-sectionTo[i-1])*t;break;
                }
                return x+(lateral-road)*walkScale;
            }
            const float start=medianLeft*widthScale;
            float x;
            if(road<=medianLeft)x=road*widthScale-(medianWidth-medianBase*widthScale)*.5f;
            else if(road>=medianLeft+medianBase)x=road*widthScale+(medianWidth-medianBase*widthScale)*.5f;
            else x=start-(medianWidth-medianBase*widthScale)*.5f+
                   (road-medianLeft)/std::max(.0001f,medianBase)*medianWidth;
            return x+(lateral-road)*walkScale;
        }
        return road * widthScale + (lateral - road);
    }

    // A point across the road, `lateral` from the middle (right positive)
    // and `height` above the surface there, following the bank.
    Vec3 At(float lateral, float height) const {
        return point + right * (lateral * std::cos(bank)) + Vec3{ 0.0f, 0.0f, lateral * std::sin(bank) + height };
    }
};

// How the ends of a segment are pulled back from junctions.
struct Trim {
    float startT = 0.0f;
    float endT   = 1.0f;
};

void CrossSections(const Segment& segment,const RoadProfile& profile,std::vector<Station>& stations) {
    for(auto& station:stations) {
        station.roadV=station.distance/profile.textureLength;
        station.wallV=station.distance/profile.wallTextureLength;
        station.deckV=station.distance/8.f;
        station.deckDepth=profile.deckThickness;
        station.deckBevel=profile.deckStyle==1 ? std::min(profile.deckThickness*.65f,profile.HalfRoad()*.2f) : 0.f;
        station.customSection=true;station.medianBase=profile.MedianWidth();station.medianLeft=profile.MedianLeft();
        station.medianWidth=segment.MedianAt(station.t);
        station.widthScale=segment.LaneWidthAt(station.t)/profile.laneWidth;
        station.walkScale=profile.sidewalkWidth>.0001f ? segment.WalkAt(station.t)/profile.sidewalkWidth : 1.f;
        station.tunnelScale=segment.HeightAt(station.t)/std::max(3.5f,profile.tunnelClearance);
        station.sectionPoints=0;float from=-profile.HalfRoad(),to=-segment.WidthAt(station.t)*.5f;
        const auto point=[&] {const int i=station.sectionPoints++;station.sectionFrom[i]=from;station.sectionTo[i]=to;};
        point();
        for(int lane=0;lane<profile.Lanes();++lane) {
            if(lane==profile.lanesBackward && profile.MedianWidth()>0) {from+=profile.MedianWidth();to+=segment.MedianAt(station.t);point();}
            from+=profile.laneWidth;to+=segment.LaneSlotWidthAt(lane,station.t);point();
        }
        if(profile.lanesForward==0 && profile.MedianWidth()>0) {from+=profile.MedianWidth();to+=segment.MedianAt(station.t);point();}
    }
}

// Stations along the curve between two parameters, evenly spaced by length.
std::vector<Station> Stations(const Curve& curve, float t0, float t1, float jointStart=0, float jointEnd=0) {
    std::vector<Station> out;
    if (t1 <= t0) return out;

    // A dense table of the curve, to measure along it.
    const int dense = 256;
    std::vector<float> ts(dense + 1), lengths(dense + 1, 0.0f);
    Vec3 previous = curve.At(t0);
    for (int i = 0; i <= dense; ++i) {
        ts[i] = t0 + (t1 - t0) * (float)i / dense;
        const Vec3 p = curve.At(ts[i]);
        if (i) lengths[i] = lengths[i - 1] + Length(p - previous);
        previous = p;
    }
    const float total = lengths[dense];
    const int steps = std::clamp((int)std::ceil(total / kSampleStep), 1, 4000);

    std::vector<float> distances;
    distances.reserve(steps + 3);
    for (int s = 0; s <= steps; ++s) distances.push_back(total * (float)s / steps);
    if (jointStart > 0 || jointEnd > 0) {
        if (jointStart > 0) distances.push_back(std::min(jointStart, total * .25f));
        if (jointEnd > 0) distances.push_back(total - std::min(jointEnd, total * .25f));
        std::sort(distances.begin(), distances.end());
        distances.erase(std::unique(distances.begin(), distances.end()), distances.end());
    }
    int cursor = 0;
    for (float want : distances) {
        while (cursor < dense - 1 && lengths[cursor + 1] < want) ++cursor;
        const float span = lengths[cursor + 1] - lengths[cursor];
        const float f = span > 1e-6f ? (want - lengths[cursor]) / span : 0.0f;
        const float t = ts[cursor] + (ts[cursor + 1] - ts[cursor]) * std::clamp(f, 0.0f, 1.0f);

        Station station;
        station.point = curve.At(t);
        station.forward = HorizontalDirection(curve.Tangent(t),
                                              HorizontalDirection(curve.p3 - curve.p0));
        station.right = RightOf(station.forward);
        station.distance = want;
        station.t = t;
        out.push_back(station);
    }
    return out;
}

// The lane textures of a profile, left to right, and whether each is mirrored
// (its marking, drawn on the texture's left edge, on the lane's right).
struct LanePaint { std::string texture; bool mirrored; };

std::vector<LanePaint> LanePaints(const RoadProfile& p) {
    std::vector<LanePaint> out;
    const int lanes = p.Lanes();
    for (int k = 0; k < lanes; ++k) {
        if (k < p.lanesBackward) {
            // Left of the centre line: the marking is on the side towards it.
            out.push_back({ k == p.lanesBackward - 1 ? p.laneCentre : p.laneInner, true });
        } else {
            out.push_back({ k == p.lanesBackward ? p.laneCentre : p.laneInner, false });
        }
    }
    return out;
}

// Builds the strips of a stretch of road between stations [first, last].
// Lanes a road has that the road it meets at an end does not: they narrow
// away to nothing towards that end, the outer edge drawing in and the whole
// cross-section sliding over so it meets the other road edge to edge.
// Counts per end (A, B) and side (0 left: backward lanes, 1 right: forward).
struct StretchTaper {
    float customDividers[2]{}; // approach metres where the lane's own stripe is replaced
    int   lanes[2][2] = { { 0, 0 }, { 0, 0 } };
    float slide[2] = { 0.0f, 0.0f };   // sideways, at each end, to meet the other road edge to edge
    // How far from each end (A, B) each wall (0 left, 1 right) is left out:
    // where the road runs side by side with another split off at the same
    // node (an exit), until the two have parted.
    float wallSkip[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
    bool wallEnd[2][2]{};
    float length = 60.0f;
    float total = 0.0f;
    bool Any() const {
        return lanes[0][0] || lanes[0][1] || lanes[1][0] || lanes[1][1] || slide[0] != 0.0f || slide[1] != 0.0f;
    }
    bool WallAt(int side, float from, float to) const {
        const int k = side > 0 ? 1 : 0;
        return from >= wallSkip[0][k] - 1e-3f && to <= total - wallSkip[1][k] + 1e-3f;
    }
};

struct MedianPaintFrame { float offset=0, scale=1.f/32.f; };

void BuildStretch(const RoadProfile& p, const std::vector<Station>& stations, size_t first, size_t last,
                  float crossBefore, float crossAfter, float medianBefore, float medianAfter, MeshPiece& piece,
                  const StretchTaper& taper, bool capStart, bool capEnd,
                  bool medianCapStart,bool medianCapEnd,const MedianPaintFrame& paint, float jointStart, float jointEnd) {
    // Where a point across the road lands once the tapers are applied.
    const auto remap = [&](const Station& station, float lateral) {
        const float distance = station.distance;
        const float x = station.Across(lateral, p.HalfRoad());
        if (!taper.Any()) return x;
        const float lane = p.laneWidth * station.widthScale, half = station.Across(p.HalfRoad(),p.HalfRoad());
        const auto open = [&](float d) {
            const float t = std::clamp(d / std::max(1.0f, taper.length), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };
        const float wa = open(distance), wb = open(taper.total - distance);
        float shrink[2], region[2];
        for (int side = 0; side < 2; ++side) {
            shrink[side] = lane * (taper.lanes[0][side] * (1.0f - wa) + taper.lanes[1][side] * (1.0f - wb));
            region[side] = lane * (float)std::max(taper.lanes[0][side], taper.lanes[1][side]);
        }
        float out = x;
        if (region[1] > 0.0f) {
            const float from = half - region[1];
            if (x >= half) out -= shrink[1];
            else if (x > from) out -= shrink[1] * (x - from) / region[1];
        }
        if (region[0] > 0.0f) {
            const float from = -half + region[0];
            if (x <= -half) out += shrink[0];
            else if (x < from) out += shrink[0] * (from - x) / region[0];
        }
        return out + taper.slide[0] * (1.0f - wa) + taper.slide[1] * (1.0f - wb);
    };
    // Tunnel and deck rows use the same remapping, grade and bank as the road.
    const auto structurePoint = [&](const Station& s, float lateral, float height) {
        if(p.tunnelStyle && height>std::max(0.f,p.sidewalkHeight)+.001f)height*=s.tunnelScale;
        return s.At(remap(s, lateral), height);
    };
    const auto structureCollision = [&](const std::array<Vec3,4>& corners,const Vec3& normal) {
        const bool reversed = Dot(Cross(corners[1] - corners[0], corners[2] - corners[0]), normal) < 0;
        piece.overhead.push_back({corners[0], corners[reversed ? 2 : 1], corners[reversed ? 1 : 2]});
        piece.overhead.push_back({corners[0], corners[reversed ? 3 : 2], corners[reversed ? 2 : 3]});
    };
    const auto renderPanel = [&](MeshGroup& group, const std::array<Vec3, 4>& corners, const Vec3& normal,
                                    float v0, float v1, int turns=0) {
        const float width = Length(corners[1] - corners[0]) / 8.0f;
        const float endWidth = Length(corners[2] - corners[3]) / 8.0f;
        const u32 grey = Grey(0.5f);
        AddQuad(group, Vertex(corners[0], normal, 0, v0, grey), Vertex(corners[1], normal, width, v0, grey),
                Vertex(corners[2], normal, endWidth, v1, grey), Vertex(corners[3], normal, 0, v1, grey), normal,turns);
    };
    const auto structurePanel = [&](MeshGroup& group, const std::array<Vec3,4>& corners, const Vec3& normal,
                                    float v0, float v1, int turns=0) {
        renderPanel(group,corners,normal,v0,v1,turns);
        structureCollision(corners,normal);
    };
    const auto wallEnds = [&](size_t i, int side) {
        return std::pair{
            (i == 0 ? (capStart || taper.wallEnd[0][side>0]) : !taper.WallAt(side, stations[i-1].distance, stations[i].distance)),
            (i+2 == stations.size() ? (capEnd || taper.wallEnd[1][side>0]) : !taper.WallAt(side, stations[i+1].distance, stations[i+2].distance))};
    };
    if (p.bridge && p.deckThickness > 0.01f) {
        MeshGroup& g = piece.Group(p.deckTexture);
        for (size_t i = first; i < last; ++i) {
            const Station& s0 = stations[i];
            const Station& s1 = stations[i + 1];
            const float v0=s0.deckV, v1=s1.deckV;
            const Vec3 down{0,0,-1};
            const auto bottom=[&](const Station& row,int side) {
                const float edge=remap(row,side*p.Edge(side));
                const float drop=p.sideRoad && p.Walk(side) ? p.sidewalkHeight : 0.f;
                return row.At(edge-side*row.deckBevel,drop-row.deckDepth);
            };
            // MW projects a wall triangle's longest edge vertically. On a banked
            // deck that puts the underside's diagonal through the driving lanes.
            renderPanel(g, {bottom(s0,-1),bottom(s0,1),bottom(s1,1),bottom(s1,-1)}, down, v0, v1);
            for (int side = -1; side <= 1; side += 2) {
                const Vec3 n = s0.right * (float)side;
                const float x = p.Edge(side) * side;
                const float top = p.Walk(side) ? p.sidewalkHeight : 0.0f;
                const float drop=p.sideRoad ? top : 0.f;
                const Vec3 knee0=structurePoint(s0,x,drop+s0.deckBevel-s0.deckDepth);
                const Vec3 knee1=structurePoint(s1,x,drop+s1.deckBevel-s1.deckDepth);
                if (s0.deckBevel>0 || s1.deckBevel>0)
                    structurePanel(g,{bottom(s0,side),knee0,knee1,bottom(s1,side)}, Normalize(n+down),v0,v1);
                structurePanel(g,{knee0,structurePoint(s0,x,top),structurePoint(s1,x,top),knee1},n,v0,v1);
            }
        }
    }
    if (p.tunnelStyle != 0) {
        const float top = std::max(3.5f, p.tunnelClearance);
        const float bevel = p.tunnelStyle == 2 ? std::min(0.8f, p.HalfRoad() * 0.24f) : 0.0f;
        const Vec3 down{0, 0, -1};
        const float l = -p.Edge(-1), r = p.Edge(1);
        const auto& at = structurePoint;
        for (size_t i = first; i < last; ++i) {
            const Station& a = stations[i];
            const Station& b = stations[i + 1];
            const float v0 = a.distance / 8.0f, v1 = b.distance / 8.0f;
            auto& roof = piece.Group(p.tunnelRoofTexture);
            structurePanel(roof, {at(a, l + bevel, top), at(a, r - bevel, top),
                                  at(b, r - bevel, top), at(b, l + bevel, top)}, down, v0, v1, p.roofQuarterTurns);
            for (int side : {-1, 1}) {
                if (!taper.WallAt(side, a.distance, b.distance)) continue;
                const float x = p.Edge(side) * side, inner = x - bevel * side;
                const float knee = top - bevel;
                const Vec3 inward = a.right * float(-side);
                if (bevel > 0)
                    structurePanel(roof, {at(a, x, knee), at(a, inner, top), at(b, inner, top), at(b, x, knee)},
                                   Normalize(inward + down), v0, v1, p.roofQuarterTurns);
            }
            for (int side : {-1, 1}) {
                if (!taper.WallAt(side, a.distance, b.distance)) continue;
                const float x = p.Edge(side) * side, knee = top - bevel;
                const Vec3 inward = a.right * float(-side);
                const float floor = p.Walk(side) ? p.sidewalkHeight : 0.0f;
                const Vec3 pa = at(a, x, floor), pb = at(b, x, floor);
                if(p.wallStyle==3) {
                    // Tunnel roof remains visible; side walls are collision only.
                    structureCollision({pa,at(a,x,knee),at(b,x,knee),pb},inward);
                    continue;
                }
                auto& wall = piece.Group(p.wallTexture);
                const auto caps=wallEnds(i,side);
                WallShell(wall,piece,{pa,at(a,x,knee),at(b,x,knee),pb},a.right*float(side),b.right*float(side),
                          inward,p.wallThickness,v0,v1,Grey(.5f),p.wallQuarterTurns,caps.first,caps.second,true);
            }
        }
    }
    const u32 color = Grey(0.5f);   // lit afterwards (LightPieces)
    const Vec3 up{ 0.0f, 0.0f, 1.0f };
    const float half = p.HalfRoad();
    const float lane = p.laneWidth;
    const float median = p.MedianWidth();
    const float medianLeft = p.MedianLeft();
    const std::vector<LanePaint> paints = LanePaints(p);

    auto at = [&](const Station& s, float lateral, float height) { return s.At(remap(s, lateral), height); };
    const auto medianTop=[&](const Station& station,int side,float height) {
        const float left=remap(station,medianLeft),right=remap(station,medianLeft+median);
        const float width=p.medianType==4 ? std::min(.3f,(right-left)*.5f) : right-left;
        return station.At((left+right)*.5f+side*width*.5f,height);
    };
    // Where a lane starts across the road: the backward lanes from the left
    // edge, then the median, then the forward lanes.
    const auto laneStart = [&](size_t k) {
        return -half + lane * (float)k + ((int)k >= p.lanesBackward ? median : 0.0f);
    };
    // The median opens out before a junction: the road runs through.
    const auto medianOpen = [&](const Station& s0, const Station& s1) {
        return s1.distance <= medianBefore + 0.01f || s0.distance >= medianAfter - 0.01f;
    };
    const auto raisedMedian=[&](size_t i) {
        return median>.01f&&p.medianType>=2&&!medianOpen(stations[i],stations[i+1])&&
            !(stations[i+1].distance<=crossBefore+.01f||stations[i].distance>=crossAfter-.01f);
    };

    for (size_t i = first; i < last; ++i) {
        const Station& s0 = stations[i];
        const Station& s1 = stations[i + 1];

        // A pedestrian crossing: the stripes across the whole road instead
        // of the lanes, over the last few units before a junction.
        const bool crossing = s1.distance <= crossBefore + 0.01f || s0.distance >= crossAfter - 0.01f;
        const float totalLength = stations.back().distance;
        const bool atStartJoint = jointStart > 0 && s1.distance <= std::min(jointStart, totalLength * .25f);
        const bool atEndJoint = jointEnd > 0 && s0.distance >= totalLength - std::min(jointEnd, totalLength * .25f);
        // Replace the pavement strip itself so the joint follows the bank without a second surface.
        const auto surface = [&](const std::string& texture, float left, float right, float height,
                                 float u0, float u1, float v0, float v1, int turns = 0, float rise = 0.f) {
            const bool joint = atStartJoint || atEndJoint;
            if (joint) {
                u0 = left / 1.44f;
                u1 = right / 1.44f;
                const float origin = atStartJoint ? 0.f : totalLength;
                v0 = .5f + (s0.distance - origin) / .36f;
                v1 = .5f + (s1.distance - origin) / .36f;
            }
            auto& g = piece.Group(joint ? "TRN_EXPANSIONJOINT_STEEL_01_D" : texture);
            const Vec3 a = at(s0,left,height), b = at(s0,right,height+rise);
            const Vec3 c = at(s1,right,height+rise), d = at(s1,left,height);
            Vec3 normal = up;
            if (rise != 0.f && Length(Cross(b-a,d-a)) > .0001f) {
                normal = Normalize(Cross(b-a,d-a));
                if (Dot(normal,up) < 0.f) normal = normal * -1.f;
            }
            AddQuad(g, Vertex(a,normal,u0,v0,color), Vertex(b,normal,u1,v0,color),
                       Vertex(c,normal,u1,v1,color), Vertex(d,normal,u0,v1,color), normal, joint ? 0 : turns);
        };
        if (crossing) {
            const float depth0 = s0.distance <= crossBefore + 0.01f ? s0.distance : s0.distance - crossAfter;
            const float depth1 = s1.distance <= crossBefore + 0.01f ? s1.distance : s1.distance - crossAfter;
            const float v0 = depth0 / kCrosswalkDepth, v1 = depth1 / kCrosswalkDepth;
            const float u0 = -half / kCrosswalkTile, u1 = half / kCrosswalkTile;
            surface(kCrosswalkTexture, -half, half, 0, u0, u1, v0, v1);
        }
        // Lanes.
        for (size_t k = 0; k < paints.size() && !crossing; ++k) {
            const float x0 = laneStart(k);
            const float x1 = x0 + lane;
            const float u0 = paints[k].mirrored ? 1.0f : 0.0f;
            const float u1 = 1.0f - u0;
            const float v0=s0.roadV, v1=s1.roadV;
            const bool backward=int(k)<p.lanesBackward;
            const int ordinal=backward ? p.lanesBackward-1-int(k) : int(k)-p.lanesBackward;
            const bool replaceStripe=ordinal>0 && (backward ? s0.distance<taper.customDividers[0]
                                                           : totalLength-s1.distance<taper.customDividers[1]);
            // Sample the unpainted interior of this lane. The approach supplies its own stripe.
            surface(paints[k].texture, x0, x1, 0, replaceStripe ? .25f : u0, replaceStripe ? .75f : u1, v0, v1);
        }

        // The median.
        if (median > 0.01f && !crossing) {
            const float m0 = medianLeft, m1 = medianLeft + median;
            const float v0 = paint.offset+s0.distance*paint.scale, v1 = paint.offset+s1.distance*paint.scale;
            if (medianOpen(s0, s1) || p.medianType == 1) {
                // Painted, or opened up before a junction: flat on the road.
                const float w = medianOpen(s0, s1) ? median / 8.0f : 1.0f;
                const float u0=paint.scale<0 ? w : 0.f,u1=w-u0;
                surface(medianOpen(s0, s1) ? "RDP_INTERSECTMIDTILE" : p.MedianTexture(),
                        m0, m1, 0, u0, u1, v0, v1, medianOpen(s0, s1) ? 0 : p.medianQuarterTurns);
            } else {
                // Raised: a top and a kerb or barrier face either side.
                const float h = p.medianType == 4 ? std::max(0.3f, p.medianHeight) : p.medianHeight;
                MeshGroup& g = piece.Group(p.MedianTexture());
                AddQuad(g, Vertex(medianTop(s0,-1,h), up, 0, v0, color), Vertex(medianTop(s0,1,h), up, 1, v0, color),
                        Vertex(medianTop(s1,1,h), up, 1, v1, color), Vertex(medianTop(s1,-1,h), up, 0, v1, color), up, p.medianQuarterTurns);
                for (int side = -1; side <= 1; side += 2) {
                    const float foot = side < 0 ? m0 : m1;
                    const Vec3 n = s0.right * (float)side;
                    const float uTop = p.medianType == 4 ? 1.0f : std::clamp(h / std::max(median, 0.01f), 0.0f, 1.0f);
                    AddQuad(g, Vertex(at(s0, foot, 0), n, 0, v0, color), Vertex(medianTop(s0,side,h), n, uTop, v0, color),
                            Vertex(medianTop(s1,side,h), n, uTop, v1, color), Vertex(at(s1, foot, 0), n, 0, v1, color), n, p.medianQuarterTurns);
                }
            }
        }

        // Close the actual raised run, including painted/raised transitions and
        // openings before junctions. Piece subdivision never adds an inner cap.
        if(raisedMedian(i)) {
            const auto cap=[&](const Station& station,bool start) {
                const float h=p.medianType==4 ? std::max(.3f,p.medianHeight) : p.medianHeight;
                if(h<=.001f)return;
                const float left=medianLeft,right=left+median;
                const auto normal=station.forward*(start ? -1.f : 1.f);
                auto& g=piece.Group(p.MedianTexture());const auto firstIndex=g.indices.size();
                AddQuad(g,Vertex(at(station,left,0),normal,0,0,color),Vertex(at(station,right,0),normal,1,0,color),
                    Vertex(medianTop(station,1,h),normal,1,1,color),Vertex(medianTop(station,-1,h),normal,0,1,color),normal,p.medianQuarterTurns);
                for(size_t k=firstIndex;k+2<g.indices.size();k+=3)
                    piece.overhead.push_back({g.vertices[g.indices[k]].position,g.vertices[g.indices[k+1]].position,g.vertices[g.indices[k+2]].position});
            };
            if(i==0 ? medianCapStart : !raisedMedian(i-1))cap(s0,true);
            if(i+2==stations.size() ? medianCapEnd : !raisedMedian(i+1))cap(s1,false);
        }

        // Sidewalks: the top, and the kerb face towards the road.
        for (int side = -1; side <= 1; side += 2) {
            if (!p.Walk(side)) continue;
            const float h = p.sidewalkHeight;
            const float v0=s0.roadV, v1=s1.roadV;
            const float kerbU = std::clamp(h / std::max(p.sidewalkWidth, 0.01f), 0.0f, 1.0f);
            const float inner = half * side;
            const float outer = (half + p.sidewalkWidth) * side;
            const float uIn = (side < 0)!=s0.reverseUv ? 1.0f : 0.0f;
            const float uOut = 1.0f - uIn;
            surface(p.sidewalkTexture, inner, outer, p.WalkInnerHeight(), uIn, uOut, v0, v1,
                    p.sidewalkQuarterTurns, h - p.WalkInnerHeight());
            if (p.sideRoad) continue;
            MeshGroup& g = piece.Group(p.sidewalkTexture);
            const Vec3 face0 = s0.right * (float)-side;
            AddQuad(g, Vertex(at(s0, inner, 0), face0, 0, v0, color), Vertex(at(s0, inner, h), face0, kerbU, v0, color),
                    Vertex(at(s1, inner, h), face0, kerbU, v1, color), Vertex(at(s1, inner, 0), face0, 0, v1, color),
                    face0, p.sidewalkQuarterTurns);
            // The outside edge can be seen from an adjoining road or below.
            // Bridge decks already provide this face.
            if (!p.bridge || p.deckThickness <= 0.01f) {
                const Vec3 outward = s0.right * float(side);
                AddQuad(g, Vertex(at(s0, outer, 0), outward, 0, v0, color),
                        Vertex(at(s0, outer, h), outward, kerbU, v0, color),
                        Vertex(at(s1, outer, h), outward, kerbU, v1, color),
                        Vertex(at(s1, outer, 0), outward, 0, v1, color), outward, p.sidewalkQuarterTurns);
            }
        }

        // Walls on the outer edges: flat (faced both ways), a guardrail, or
        // -- for a model -- nothing here (the model is stood along the edge).
        for (int side = -1; side <= 1; side += 2) {
            if (p.tunnelStyle != 0 || !p.Wall(side) || p.wallHeight < 0.05f || p.wallStyle == 2 || p.wallStyle==3) continue;
            if (!taper.WallAt(side, s0.distance, s1.distance)) continue;
            MeshGroup& g = piece.Group(p.wallTexture);
            const float x = p.Edge(side) * side;
            const float base = p.Walk(side) ? p.sidewalkHeight : 0.0f;
            const float v0=s0.wallV, v1=s1.wallV;
            if (p.wallStyle == 0) {
                const float top = base + p.wallHeight;
                const auto caps=wallEnds(i,side);
                WallShell(g,piece,{at(s0,x,base),at(s0,x,top),at(s1,x,top),at(s1,x,base)},
                          s0.right*float(side),s1.right*float(side),s0.right*float(-side),p.wallThickness,
                          v0,v1,color,p.wallQuarterTurns,caps.first,caps.second);
                continue;
            }
            // A guardrail: a W-shaped steel beam, its profile scaled to the
            // wall height, on posts every two units.
            const float scale = p.wallHeight / 0.8f;
            static const float profile[][2] = { { 0.00f, 0.42f }, { 0.07f, 0.50f }, { 0.02f, 0.60f },
                                                { 0.07f, 0.70f }, { 0.00f, 0.80f } };
            const float in = (float)-side;     // towards the road
            for (int k = 0; k + 1 < 5; ++k) {
                const float xa = x + in * profile[k][0] * scale, ha = base + profile[k][1] * scale;
                const float xb = x + in * profile[k + 1][0] * scale, hb = base + profile[k + 1][1] * scale;
                const float ua = (float)k / 4.0f, ub = (float)(k + 1) / 4.0f;
                for (int face = -1; face <= 1; face += 2) {
                    const Vec3 n = s0.right * (in * (float)face);
                    AddQuad(g, Vertex(at(s0, xa, ha), n, ua, v0, color), Vertex(at(s0, xb, hb), n, ub, v0, color),
                            Vertex(at(s1, xb, hb), n, ub, v1, color), Vertex(at(s1, xa, ha), n, ua, v1, color), n);
                }
            }
            // A post where a multiple of two units falls in this step.
            const float post = std::ceil(s0.distance / 2.0f) * 2.0f;
            if (post < s1.distance) {
                const float f = (post - s0.distance) / std::max(1e-4f, s1.distance - s0.distance);
                Station s = s0;
                s.point = s0.point + (s1.point - s0.point) * f;
                const float w = 0.06f * scale, px = x - in * 0.08f * scale;
                const Vec3 c[4] = { at(s, px - w, 0), at(s, px + w, 0), at(s, px + w, 0), at(s, px - w, 0) };
                const Vec3 along = s0.forward * w;
                const Vec3 corners[4] = { c[0] - along, c[1] - along, c[2] + along, c[3] + along };
                const float top = base + 0.78f * scale;
                for (int k = 0; k < 4; ++k) {
                    const Vec3 a = corners[k] + Vec3{ 0, 0, base }, b = corners[(k + 1) % 4] + Vec3{ 0, 0, base };
                    const Vec3 n = HorizontalDirection(Cross(b - a, up), s0.right);
                    AddQuad(g, Vertex(a, n, 0, 0, color), Vertex({ a.x, a.y, a.z - base + top }, n, 0, 1, color),
                            Vertex({ b.x, b.y, b.z - base + top }, n, 1, 1, color), Vertex(b, n, 1, 0, color), n);
                }
            }
        }
    }

    // Close exposed sidewalk ends, but never the internal boundaries between
    // baked pieces or the mouths of connected junctions.
    for (bool start : {true, false}) {
        if (!(start ? capStart : capEnd)) continue;
        const auto& station = start ? stations[first] : stations[last];
        const Vec3 facing = station.forward * (start ? -1.f : 1.f);
        for (int side : {-1, 1}) {
            if (!p.Walk(side) || p.sidewalkHeight <= 0.001f) continue;
            const float inner = half * side, outer = p.Edge(side) * side;
            const Vec3 a = at(station, inner, 0), b = at(station, outer, 0);
            const Vec3 c = at(station, outer, p.sidewalkHeight), d = at(station, inner, p.sidewalkHeight);
            auto& group = piece.Group(p.sidewalkTexture);
            const float width = Length(b - a) / std::max(p.textureLength, .01f);
            const float height = p.sidewalkHeight / std::max(p.sidewalkWidth, .01f);
            AddQuad(group, Vertex(a, facing, 0, 0, color), Vertex(b, facing, width, 0, color),
                    Vertex(c, facing, width, height, color), Vertex(d, facing, 0, height, color), facing, p.sidewalkQuarterTurns);
            piece.walls.push_back({{a, b}, false, p.sidewalkHeight, p.sidewalkSurface});
        }
    }

    // Collision, on every other cross-section: a quad every few units is
    // plenty for a car and keeps the packs small.
    std::vector<size_t> picks;
    for (size_t i = first; i <= last; i += 2) picks.push_back(i);
    if (picks.back() != last) picks.push_back(last);
    const auto edge = [&](float lateral, float height) {
        std::vector<Vec3> line;
        for (size_t i : picks) line.push_back(at(stations[i], lateral, height));
        return line;
    };
    CollisionStrip road;
    road.left = edge(-half, 0.0f);
    road.right = edge(half, 0.0f);
    road.surface = kSurfaceRoad;
    piece.strips.push_back(road);
    for (int side = -1; side <= 1; side += 2) {
        if (!p.Walk(side)) continue;
        CollisionStrip walk;
        walk.left = edge(side < 0 ? -p.Edge(-1) : half, side < 0 ? p.sidewalkHeight : p.WalkInnerHeight());
        walk.right = edge(side < 0 ? -half : p.Edge(1), side < 0 ? p.WalkInnerHeight() : p.sidewalkHeight);
        walk.surface = p.sidewalkSurface;
        walk.namedSurface = p.sideRoad || p.sidewalkSurface!=kSurfaceSidewalk;
        piece.strips.push_back(walk);
        if (p.sideRoad) continue;
        CollisionWall kerb;
        kerb.points = edge(half * side, 0.0f);
        kerb.barrier = false;
        kerb.height = p.sidewalkHeight;
        kerb.surface = p.sidewalkSurface;
        if (p.sidewalkHeight > 0.02f) {
            piece.walls.push_back(kerb);
            kerb.points = edge(p.Edge(side) * side, 0.0f);
            piece.walls.push_back(std::move(kerb));
        }
    }
    for (int side = -1; side <= 1; side += 2) {
        if (p.tunnelStyle != 0 || !p.Wall(side) || p.wallHeight < 0.05f || (p.wallStyle==0 && p.wallThickness>0)) continue;
        // In runs, leaving out where the wall is (see StretchTaper).
        CollisionWall wall;
        wall.barrier = p.wallStyle!=3;
        wall.height=p.wallStyle==3 ? p.wallHeight : 0.f;
        for (size_t i : picks) {
            const float d = stations[i].distance;
            if (!taper.WallAt(side, d, d)) {
                if (wall.points.size() >= 2) piece.walls.push_back(wall);
                wall.points.clear();
                continue;
            }
            wall.points.push_back(at(stations[i], p.Edge(side) * side, p.Walk(side) ? p.sidewalkHeight : 0.0f));
        }
        if (wall.points.size() >= 2) piece.walls.push_back(wall);
    }
    // A raised median: its top, and a kerb -- or for a barrier, a wall nothing
    // gets over -- along both sides, where it is not opened for a junction.
    if (median > 0.01f && p.medianType >= 2) {
        std::vector<std::vector<size_t>> runs;
        for(size_t i=first;i<last;++i)if(raisedMedian(i)) {
            if(runs.empty()||runs.back().back()!=i)runs.push_back({i});
            runs.back().push_back(i+1);
        }
        for (const auto& run : runs) {
            if (run.size() < 2) continue;
            const auto line = [&](float lateral, float height) {
                std::vector<Vec3> out;
                for (size_t i : run) out.push_back(at(stations[i], lateral, height));
                return out;
            };
            const float h = p.medianType == 4 ? std::max(0.3f, p.medianHeight) : p.medianHeight;
            if (p.medianType == 4) {
                for (float x : { medianLeft, medianLeft + median }) {
                    CollisionWall barrier;
                    barrier.points = line(x, 0.0f);
                    barrier.barrier = true;
                    piece.walls.push_back(barrier);
                }
                continue;
            }
            CollisionStrip top;
            top.left = line(medianLeft, h);
            top.right = line(medianLeft + median, h);
            top.surface = p.medianType == 3 ? kSurfaceGrass : kSurfaceSidewalk;
            piece.strips.push_back(top);
            for (float x : { medianLeft, medianLeft + median }) {
                CollisionWall kerb;
                kerb.points = line(x, 0.0f);
                kerb.barrier = false;
                kerb.height = h;
                kerb.surface = kSurfaceSidewalk;
                piece.walls.push_back(kerb);
            }
        }
    }
}


// The bank of every station: from the curvature in auto mode, smoothed along
// the road, and eased to flat over the last stretch at ends that need it.
void Bank(const RoadProfile& p, const Curve& curve, std::vector<Station>& stations, bool easeStart, bool easeEnd) {
    if (stations.size() < 2) return;
    const float limit = Radians(std::clamp(p.bankMax, 0.0f, 45.0f));
    std::vector<float> raw(stations.size(), 0.0f);
    if (p.bankMode == 2) {
        for (float& b : raw) b = Radians(std::clamp(p.bankAngle, -45.0f, 45.0f));
    } else {
        const float v = p.designSpeed / 3.6f;   // km/h to m/s
        for (size_t i = 0; i < stations.size(); ++i) {
            const Vec3 d1 = curve.Tangent(stations[i].t), d2 = curve.Second(stations[i].t);
            const float speed2 = d1.x * d1.x + d1.y * d1.y;
            if (speed2 < 1e-8f) continue;
            // Signed curvature in plan: positive turning left, where the
            // right edge is the outside and goes up.
            const float k = (d1.x * d2.y - d1.y * d2.x) / (speed2 * std::sqrt(speed2));
            raw[i] = std::clamp(std::atan(v * v * k / 9.81f), -limit, limit);
        }
        // Smoothed over about 16 units either way.
        std::vector<float> smooth(raw.size(), 0.0f);
        const int window = 8;
        for (size_t i = 0; i < raw.size(); ++i) {
            float sum = 0.0f;
            int count = 0;
            for (int k = -window; k <= window; ++k) {
                const long j = (long)i + k;
                if (j < 0 || j >= (long)raw.size()) continue;
                sum += raw[(size_t)j];
                ++count;
            }
            smooth[i] = count ? sum / count : 0.0f;
        }
        raw = std::move(smooth);
    }
    const float total = stations.back().distance;
    const float taper = std::min(25.0f, total * 0.35f);
    for (size_t i = 0; i < stations.size(); ++i) {
        float ease = 1.0f;
        const float d = stations[i].distance;
        if (easeStart && taper > 0.01f) {
            const float t = std::clamp(d / taper, 0.0f, 1.0f);
            ease = std::min(ease, t * t * (3.0f - 2.0f * t));
        }
        if (easeEnd && taper > 0.01f) {
            const float t = std::clamp((total - d) / taper, 0.0f, 1.0f);
            ease = std::min(ease, t * t * (3.0f - 2.0f * t));
        }
        stations[i].bank = raw[i] * ease;
    }
}

void TieBank(const RoadProfile& profile, std::vector<Station>& stations) {
    if(stations.size()<2 || (profile.tieSlopeA==0 && profile.tieSlopeB==0))return;
    const float total=stations.back().distance, blend=std::min(10.f,total*.5f);
    if(blend<=.0001f)return;
    const auto weight=[&](float distance){const float t=std::clamp(1.f-distance/blend,0.f,1.f);return t*t*(3-2*t);};
    for(auto& station:stations) {
        const float a=profile.tieSlopeA!=0 ? weight(station.distance) : 0;
        const float b=profile.tieSlopeB!=0 ? weight(total-station.distance) : 0;
        station.bank=station.bank*(1-a-b)+std::atan(profile.tieSlopeA)*a+std::atan(profile.tieSlopeB)*b;
    }
}

// Endpoint edits must not overwrite the profile or the opposite endpoint.
// Smoothstep has zero slope at both ends, so successive spans meet smoothly.
void NodeBanks(std::vector<Station>& stations, std::optional<float> a, std::optional<float> b) {
    if (stations.size()<2 || (!a && !b)) return;
    const float total=stations.back().distance;
    if (total<=.0001f) return;
    const float da=a ? Radians(*a)-stations.front().bank : 0.f;
    const float db=b ? Radians(*b)-stations.back().bank : 0.f;
    for (auto& station:stations) {
        const float t=std::clamp(station.distance/total,0.f,1.f), w=t*t*(3-2*t);
        const float angle=a && b ? Radians(*a)*(1-w)+Radians(*b)*w : station.bank+da*(1-w)+db*w;
        station.bank=std::clamp(angle,-kPi*.25f,kPi*.25f);
    }
}

float StationBankAt(const std::vector<Station>& stations, float t) {
    for (size_t i=1;i<stations.size();++i) if (stations[i].t>=t) {
        const auto& a=stations[i-1]; const auto& b=stations[i];
        const float f=b.t>a.t ? std::clamp((t-a.t)/(b.t-a.t),0.f,1.f) : 0.f;
        return a.bank+(b.bank-a.bank)*f;
    }
    return stations.empty() ? 0.f : stations.back().bank;
}

void ApplyBanking(const RoadProfile& profile, const Curve& curve, std::vector<Station>& stations,
                  bool easeA, bool easeB, std::optional<float> a, std::optional<float> b) {
    if (stations.size()<2) return;
    // Junction trimming must sample the same bank field as the traffic lanes.
    const bool trimmed=stations.front().t>0 || stations.back().t<1;
    auto full=trimmed ? Stations(curve,0.f,1.f) : std::vector<Station>{};
    auto& field=trimmed ? full : stations;
    if (profile.bankMode!=0) Bank(profile,curve,field,easeA,easeB);
    TieBank(profile,field);
    NodeBanks(field,a,b);
    if (trimmed) for (auto& station:stations) station.bank=StationBankAt(field,station.t);
}

// A wall built of a game model: the model stood along the edge every
// `wallModelSpacing`, each turned along the road there. Returned as poles
// without a lamp, so they draw and bake as the street lights do.
void PlaceWallModels(const Segment& segment, const std::vector<Station>& stations, std::vector<Pole>& out) {
    const RoadProfile& p = segment.profile;
    if (p.tunnelStyle != 0 || p.wallStyle != 2 || p.wallModel.empty() || p.wallModelSpacing < 0.5f || stations.size() < 2) return;
    const float total = stations.back().distance;
    for (int side = -1; side <= 1; side += 2) {
        if (!p.Wall(side)) continue;
        size_t cursor = 0;
        for (float at = p.wallModelSpacing * 0.5f; at < total; at += p.wallModelSpacing) {
            while (cursor + 1 < stations.size() - 1 && stations[cursor + 1].distance < at) ++cursor;
            const Station& s0 = stations[cursor];
            if (s0.openSides & (side<0 ? 1 : 2)) continue;
            const Station& s1 = stations[cursor + 1];
            const float f = std::clamp((at - s0.distance) / std::max(1e-4f, s1.distance - s0.distance), 0.0f, 1.0f);
            Station s = s0;
            s.point = s0.point + (s1.point - s0.point) * f;
            s.bank = s0.bank + (s1.bank - s0.bank) * f;
            const Vec3 forward = HorizontalDirection(s0.forward + (s1.forward - s0.forward) * f, s0.forward);
            s.right = RightOf(forward);
            Pole piece;
            piece.model = p.wallModel;
            piece.segment = segment.id;
            piece.position = s.At(s.Across(p.Edge(side)*side,p.HalfRoad()),p.Walk(side) ? p.sidewalkHeight : 0.0f);
            piece.heading = Degrees(std::atan2(forward.y, forward.x)) + p.wallModelTurn + (side < 0 ? 180.0f : 0.0f);
            piece.lamp = piece.position;
            piece.radius = 1.0f;
            piece.strength = 0.0f;
            out.push_back(piece);
        }
    }
}

// Pillars under a bridge: a square column every `pillarSpacing`, from the
// deck's underside to the ground, two side by side under a wide deck.
void PlacePillars(const Segment& segment, const std::vector<Station>& stations,
                  const Network::GroundQuery& ground, const Network::ModelBounds& bounds, MeshPiece& piece,
                  std::vector<Pole>& models,const Network::RoadObstruction& blocked) {
    const RoadProfile& p = segment.profile;
    if (!p.bridge || !p.pillarsEnabled || p.pillarSpacing < 2.0f || stations.size() < 2) return;
    const float total = stations.back().distance;
    const float w = std::max(0.3f, p.pillarWidth) * 0.5f;
    const u32 grey = Grey(0.5f);
    // Across the deck: as many as asked, spread evenly over its width.
    const int count = p.pillarCount > 0 ? std::min(p.pillarCount, 16) : (p.HalfWidth() > 7.0f ? 2 : 1);
    std::vector<float> laterals;
    for (int i = 0; i < count; ++i) laterals.push_back(-p.HalfWidth() + 2.0f * p.HalfWidth() * (i + 0.5f) / count);
    // The game catches a car on a vertical wall well above the wall's top (2-3
    // m), so a pillar's collision only rises a few metres from the ground,
    // enough for cars driving under the bridge, and none at all where that
    // would come near the deck the cars drive on.
    constexpr float kPillarCollision = 4.0f;   // from the ground up
    constexpr float kDeckClearance = 5.0f;     // between its top and the deck
    const auto collides = [&](float bottom, float deck, float& height) {
        height = std::min(height, kPillarCollision);
        return deck - (bottom + height) >= kDeckClearance;
    };
    Vec3 lo,hi;
    const bool modelValid=!p.pillarModel.empty() && bounds && bounds(p.pillarModel,lo,hi) && hi.z-lo.z>.1f;
    struct Foot {Vec3 centre;float bottom,groundZ;bool grounded;};
    struct Row {Vec3 forward;std::vector<Foot> feet;};
    const auto candidate=[&](float at) {
        auto it=std::lower_bound(stations.begin()+1,stations.end(),at,[](const Station& s,float t){return s.distance<t;});
        const auto& s1=*it;const auto& s0=*(it-1);
        const float f=std::clamp((at-s0.distance)/std::max(.0001f,s1.distance-s0.distance),0.f,1.f);
        const Vec3 point=s0.point+(s1.point-s0.point)*f;
        Row row;row.forward=HorizontalDirection(s0.forward+(s1.forward-s0.forward)*f,s0.forward);
        const Vec3 right=RightOf(row.forward);
        const float bank=s0.bank+(s1.bank-s0.bank)*f;
        for (float lateral:laterals) {
            const auto centre=point+right*(lateral*std::cos(bank))+Vec3{0,0,lateral*std::sin(bank)};
            const float top=centre.z-p.deckThickness;
            float found=0;const bool grounded=ground && ground(centre.x,centre.y,top-.5f,found);
            const float bottom=p.pillarLength>0 ? top-p.pillarLength : grounded ? found-1.f : top-30.f;
            if (top-bottom<.5f) continue;
            const float x=w*(p.pillarShape==0 ? std::abs(row.forward.x)+std::abs(right.x) : 1.f);
            const float y=w*(p.pillarShape==0 ? std::abs(row.forward.y)+std::abs(right.y) : 1.f);
            Aabb box;box.Add(Vec3{centre.x-x,centre.y-y,bottom});box.Add(Vec3{centre.x+x,centre.y+y,top});
            if (modelValid) {
                const float angle=std::atan2(row.forward.y,row.forward.x)+p.pillarModelTurn*.0174532925f;
                for (float mx:{lo.x,hi.x}) for (float my:{lo.y,hi.y})
                    box.Add(Vec3{centre.x+mx*std::cos(angle)-my*std::sin(angle),
                                 centre.y+mx*std::sin(angle)+my*std::cos(angle),top-hi.z+lo.z});
            }
            // Leave room for a vehicle under a suspended column and a margin around the footprint.
            box.min-=Vec3{.5f,.5f,4.5f};box.max+=Vec3{.5f,.5f,0};
            if (!blocked(box)) row.feet.push_back({centre,bottom,found,grounded});
        }
        return row;
    };
    float previous=-p.pillarSpacing;
    for (float at=p.pillarSpacing*.5f;at<total-2.f;at+=p.pillarSpacing) {
        auto best=candidate(at);float chosen=at;
        const float reach=.48f*p.pillarSpacing;
        const float step=std::max(.5f,reach/32.f);
        for (int i=1;best.feet.size()<laterals.size() && (i-1)*step<reach;++i) {
            const float delta=std::min(i*step,reach);
            for (float d:{-delta,delta}) {
                const float pos=at+d;
                if (pos<1.f || pos>total-1.f || pos-previous<std::min(p.pillarSpacing*.45f,2*w+1)) continue;
                auto alt=candidate(pos);
                if (alt.feet.size()>best.feet.size()) {best=std::move(alt);chosen=pos;}
                if (best.feet.size()==laterals.size()) break;
            }
        }
        if (!best.feet.empty()) previous=chosen;
        const auto forward=best.forward,right=RightOf(forward);
        for (const auto& foot:best.feet) {
            const auto centre=foot.centre;const float deck=centre.z,bottom=foot.bottom,found=foot.groundZ;
            float top=deck-p.deckThickness;const bool grounded=foot.grounded;
            // Collision from the ground it stands on (none without one).
            const float floor = grounded ? std::max(found,bottom) : bottom;

            // A game model: its top under the deck; the column fills what it
            // leaves below, down to the ground.
            if (modelValid) {
                const float heading = Degrees(std::atan2(forward.y, forward.x)) + p.pillarModelTurn;
                Pole model;
                model.model = p.pillarModel;
                model.segment = segment.id;
                model.position = { centre.x, centre.y, top - hi.z };
                model.heading = heading;
                model.lamp = model.position;
                model.radius = 1.0f;
                model.strength = 0.0f;
                models.push_back(model);
                // Its footprint, turned, collides as a wall from the ground up.
                const float turn = heading * 3.14159265f / 180.0f;
                const Vec3 ax{ std::cos(turn), std::sin(turn), 0.0f }, ay{ -ax.y, ax.x, 0.0f };
                CollisionWall wall;
                wall.barrier = false;
                wall.height = top - floor;
                wall.surface = kSurfaceWall;
                if (grounded && collides(floor, deck, wall.height)) {
                    const float xs[4] = { lo.x, hi.x, hi.x, lo.x }, ys[4] = { lo.y, lo.y, hi.y, hi.y };
                    for (int k = 0; k <= 4; ++k) {
                        const Vec3 at = model.position + ax * xs[k % 4] + ay * ys[k % 4];
                        wall.points.push_back({ at.x, at.y, floor });
                    }
                    piece.walls.push_back(std::move(wall));
                }
                const float under = model.position.z + lo.z;
                if (under - bottom < 0.3f) continue;
                top = under + 0.1f;   // the column below it, into the model a little
            }
            std::vector<Vec3> c;
            if (p.pillarShape==0) {
                c={centre-forward*w-right*w,centre+forward*w-right*w,
                   centre+forward*w+right*w,centre-forward*w+right*w};
            } else {
                const int sides=p.pillarShape==1 ? 20 : 8;
                for(int i=0;i<sides;++i) {
                    const float angle=6.28318531f*i/sides;
                    c.push_back(centre+forward*(w*std::cos(angle))+right*(w*std::sin(angle)));
                }
            }
            MeshGroup& g = piece.Group(p.pillarTexture);
            CollisionWall wall;
            wall.barrier = false;
            wall.height = top - floor;
            wall.surface = kSurfaceWall;
            const bool solid = grounded && top > floor + 0.3f && collides(floor, deck, wall.height);
            for (size_t k = 0; k < c.size(); ++k) {
                const Vec3 a = c[k], b = c[(k + 1) % c.size()];
                // Outwards, from the column's middle through this side.
                const Vec3 n = HorizontalDirection((a + b) * 0.5f - centre, right);
                const float height = (top - bottom) / 4.0f;
                AddQuad(g, Vertex({ a.x, a.y, bottom }, n, 0, 0, grey), Vertex({ a.x, a.y, top }, n, 0, height, grey),
                        Vertex({ b.x, b.y, top }, n, 1, height, grey), Vertex({ b.x, b.y, bottom }, n, 1, 0, grey), n);
                wall.points.push_back({ a.x, a.y, floor });
            }
            if(p.pillarLength>0 && (!grounded || bottom>found)) {
                const Vec3 n{0,0,-1};
                for(size_t i=1;i+1<c.size();++i) {
                    const u32 base=u32(g.vertices.size());
                    for(size_t k:{size_t(0),i,i+1})g.vertices.push_back(Vertex({c[k].x,c[k].y,bottom},n,
                        .5f+Dot(c[k]-centre,right)/(2*w),.5f+Dot(c[k]-centre,forward)/(2*w),grey));
                    const bool flip=Cross(c[i]-c[0],c[i+1]-c[0]).z>0;
                    for(u32 id:{base,base+(flip?2u:1u),base+(flip?1u:2u)})g.indices.push_back(id);
                }
            }
            wall.points.push_back(wall.points.front());
            if (solid) piece.walls.push_back(std::move(wall));
        }
    }
}

// Street lights along a stretch of road, every `poleSpacing` from half a
// spacing in, on the sides the profile asks for.
void PlacePoles(const Segment& segment, const std::vector<Station>& stations, std::vector<Pole>& out) {
    const RoadProfile& p = segment.profile;
    if (p.poleModel.empty() || p.poleSpacing < 2.0f || stations.size() < 2) return;
    const float total = stations.back().distance;
    const bool walks = p.sidewalkWidth > 0.01f;
    (void)walks;
    size_t cursor = 0;
    int index = 0;
    for (float at = p.poleSpacing * 0.5f; at < total; at += p.poleSpacing, ++index) {
        while (cursor + 1 < stations.size() - 1 && stations[cursor + 1].distance < at) ++cursor;
        const Station& s0 = stations[cursor];
        const Station& s1 = stations[cursor + 1];
        const float span = std::max(1e-4f, s1.distance - s0.distance);
        const float f = std::clamp((at - s0.distance) / span, 0.0f, 1.0f);
        const Vec3 point = s0.point + (s1.point - s0.point) * f;
        const Vec3 right = HorizontalDirection(s0.right + (s1.right - s0.right) * f, s0.right);
        const float bank = s0.bank + (s1.bank - s0.bank) * f;
        const float half = p.HalfRoad();
        const auto across=[&](float x){return s0.Across(x,half)+(s1.Across(x,half)-s0.Across(x,half))*f;};
        const float taperedHalf=across(half);

        if (p.poleSides == 4 && p.MedianWidth() > 0.01f) {
            Pole pole;
            pole.model = p.poleModel;
            pole.segment = segment.id;
            const float x = across(p.MedianLeft()+p.MedianWidth()*.5f);
            const float raised = p.medianType >= 2 && p.medianType <= 3 ? p.medianHeight : 0.0f;
            pole.position = point + right * (x * std::cos(bank)) + Vec3{ 0.0f, 0.0f, x * std::sin(bank) + raised };
            pole.heading = Degrees(std::atan2(right.y, right.x)) + p.poleTurn;
            pole.lamp = pole.position + Vec3{ 0.0f, 0.0f, p.lampHeight };
            pole.color = p.lampColor;
            pole.radius = p.lampRadius * 1.2f;   // a double-armed pole lights both ways
            pole.strength = p.lampStrength;
            out.push_back(pole);
            continue;
        }
        std::vector<int> sides;
        switch (p.poleSides) {
            case 1: sides = { -1 }; break;
            case 2: sides = { -1, 1 }; break;
            case 3: sides = { (index % 2) ? -1 : 1 }; break;
            default: sides = { 1 }; break;
        }
        for (int side : sides) {
            if (s0.openSides & (side<0 ? 1 : 2)) continue;
            const float lateral = p.Walk(side) ? taperedHalf + std::max(0.0f,std::fabs(across(p.Edge(side)*side))-taperedHalf-p.poleInset)
                                               : taperedHalf + p.poleInset;
            Pole pole;
            pole.model = p.poleModel;
            pole.segment = segment.id;
            pole.position = point + right * (lateral * (float)side * std::cos(bank)) +
                            Vec3{ 0.0f, 0.0f, lateral * (float)side * std::sin(bank) + (p.Walk(side) ? p.sidewalkHeight : 0.0f) };
            // Facing the road: towards its middle.
            const Vec3 inward = right * (float)-side;
            pole.heading = Degrees(std::atan2(inward.y, inward.x)) + p.poleTurn;
            // The lamp hangs over the road's edge, up high.
            pole.lamp = pole.position + inward * p.lampReach + Vec3{ 0.0f, 0.0f, p.lampHeight };
            pole.color = p.lampColor;
            pole.radius = p.lampRadius;
            pole.strength = p.lampStrength;
            out.push_back(pole);
        }
    }
}

// Distances run outwards from a trimmed junction mouth. Interpolate the two actual
// banked mesh stations so the paint follows the driving surface on grades and bends.
void JunctionApproach(const Node& node,const Segment& road,bool end,const std::vector<Station>& stations,
                      int exits,bool w2c,const Network::FurnitureQuery& furniture,MeshPiece& piece,std::vector<Pole>& poles) {
    const auto& mouth=end ? stations.back() : stations.front();
    const float total=stations.back().distance,limit=total*.49f;
    const float sign=end ? 1.f : -1.f;
    const float width=road.WidthAt(mouth.t),half=width*.5f;
    if(width<.1f)return;
    const auto point=[&](float x,float distance,float h=.035f) {
        const float d=std::clamp(end ? total-distance : distance,0.f,total);
        auto b=std::lower_bound(stations.begin()+1,stations.end(),d,[](const Station& s,float v){return s.distance<v;});
        if(b==stations.end())--b;
        const auto& a=*(b-1);
        const float weight=std::clamp((d-a.distance)/std::max(.00001f,b->distance-a.distance),0.f,1.f);
        return a.At(x*road.WidthAt(a.t)/width,h)*(1-weight)+b->At(x*road.WidthAt(b->t)/width,h)*weight;
    };
    const Vec3 up{0,0,1};
    const auto stripe=[&](float ax,float ad,float bx,float bd,float cx,float cd,float dx,float dd){
        if(std::max({ad,bd,cd,dd})>limit)return;
        const auto vertex=[&](float x,float d){return Vertex(point(x,d),up,.5f,.5f,0xffffffff);};
        AddQuad(piece.Group(w2c ? "ARC_STUCCO_WHITE_01_D" : road.profile.sidewalkTexture),
                vertex(ax,ad),vertex(bx,bd),vertex(cx,cd),vertex(dx,dd),up);
    };
    const auto rect=[&](float x0,float x1,float d0,float d1){stripe(x0,d0,x1,d0,x1,d1,x0,d1);};
    const float crossing=node.crosswalks ? std::min(3.5f,limit*.38f) : 0;
    if(crossing>.35f) {
        const int count=std::max(1,int((width-.4f)/1.05f));
        for(int i=0;i<count;++i){
            const float x=(i-(count-1)*.5f)*1.05f;
            rect(x-.26f,x+.26f,.12f,crossing);
        }
    }
    const int lanes=end ? road.Forward(true) : road.Backward(false);
    if(!lanes)return;
    const float stop=crossing+node.stopSetback;
    for(int lane=0;lane<lanes && lane<7;++lane) {
        const int slot=end ? road.MaxBackward()+lane : road.MaxBackward()-1-lane;
        const float x=road.LaneCentreAt(slot,mouth.t),w=road.LaneSlotWidthAt(slot,mouth.t);
        if(w<.5f)continue;
        if(node.stopLine)rect(x-w*.5f+.02f,x+w*.5f-.02f,stop,stop+.38f);
        if(node.dividerStyle && lane) {
            const float edge=x-sign*w*.5f;
            const float last=std::min(limit,stop+17);
            for(float d=stop+.4f;d<last;d+=node.dividerStyle==1 ? 1.f : 3.f)
                rect(edge-.07f,edge+.07f,d,std::min(last,d+(node.dividerStyle==1 ? 1.f : 1.5f)));
        }
        const int custom=road.laneTurns[end][lane];
        const int turns=(custom ? custom : exits)&exits;
        const float tip=stop+2.f, tail=tip+3.8f;
        if(!node.turnArrows || !turns || tail>limit)continue;
        const float u=std::min(.9f,w*.35f);
        rect(x-u*.15f,x+u*.15f,tip+1.1f,tail);
        if(turns&2)stripe(x,tip,x+u*.49f,tip+1.2f,x-u*.49f,tip+1.2f,x,tip);
        for(int side:{-1,1}) if(turns&(side<0 ? 1 : 4)) {
            const float toward=sign*side*u, branch=tip+1.5f;
            rect(std::min(x,x+toward*.63f),std::max(x,x+toward*.63f),branch-.15f,branch+.15f);
            stripe(x+toward,branch,x+toward*.53f,branch-.65f,x+toward*.53f,branch+.65f,x+toward,branch);
        }
    }
    if(w2c && node.signalMode) {
        const float walk=road.profile.Walk(end ? 1 : -1) ? road.WalkAt(mouth.t) : 0.f;
        const float lateral=sign*(half+(node.signalMode==2 ? walk+2.f : std::max(.65f,walk*.5f)));
        Pole pole; pole.segment=road.id; pole.model="XO_TRAFFICLIGHTC_1B_00"; pole.trafficSignal=true;
        pole.position=point(lateral,.0f,walk>.01f && node.signalMode==1 ? road.profile.sidewalkHeight : 0.f);
        const Vec3 toward=mouth.right*(-sign);
        pole.heading=Degrees(std::atan2(toward.y,toward.x));
        if(furniture)furniture(pole,false);
        pole.movable=node.signalMode==1;
        poles.push_back(std::move(pole));
    }
}

void PlaceCentrePosts(const Segment& segment,const std::vector<Station>& stations,std::vector<Pole>& poles) {
    const auto& p=segment.profile;
    if(p.centrePostModel.empty() || stations.size()<2 || p.centrePostSpacing<1) return;
    const float medianCentre=p.MedianLeft()+p.MedianWidth()*.5f;
    size_t i=0;
    for(float d=p.centrePostSpacing*.5f;d<stations.back().distance;d+=p.centrePostSpacing) {
        while(i+2<stations.size() && stations[i+1].distance<d)++i;
        const auto& a=stations[i];const auto& b=stations[i+1];
        const float u=(d-a.distance)/std::max(.0001f,b.distance-a.distance);
        const auto at=[&](const Station& s) {
            const float h=p.medianType>=2 && s.Across(p.MedianLeft()+p.MedianWidth(),p.HalfRoad())-
                s.Across(p.MedianLeft(),p.HalfRoad())>.01f ? p.medianHeight : 0.f;
            return s.At(s.Across(medianCentre,p.HalfRoad()),h);
        };
        Pole post; post.model=p.centrePostModel;post.segment=segment.id;
        post.position=at(a)*(1-u)+at(b)*u;post.lamp=post.position;
        const Vec3 tangent=a.forward*(1-u)+b.forward*u;
        post.heading=Degrees(std::atan2(tangent.y,tangent.x));
        poles.push_back(std::move(post));
    }
}

void PlaceTunnelLights(const Segment& segment,const std::vector<Station>& stations,std::vector<Pole>& out) {
    const auto& p=segment.profile;
    if(!p.tunnelLights||!p.tunnelStyle||p.tunnelLightSpacing<2||stations.size()<2)return;
    size_t cursor=0;
    for(float at=p.tunnelLightSpacing*.5f;at<stations.back().distance;at+=p.tunnelLightSpacing) {
        while(cursor+1<stations.size()-1&&stations[cursor+1].distance<at)++cursor;
        const auto& a=stations[cursor];const auto& b=stations[cursor+1];
        const float f=std::clamp((at-a.distance)/std::max(.0001f,b.distance-a.distance),0.f,1.f);
        const float t=a.t+(b.t-a.t)*f;Station s=a;s.point=a.point+(b.point-a.point)*f;s.bank=a.bank+(b.bank-a.bank)*f;
        const auto tangent=Normalize(b.point-a.point);s.right=RightOf(HorizontalDirection(tangent));
        const float half=std::max(.1f,segment.WidthAt(t)*.5f-.2f),offset=std::clamp(p.tunnelLightOffset,-half,half);
        Pole light;light.model=p.tunnelLightModel;light.segment=segment.id;
        light.position=s.At(offset,std::max(.1f,segment.HeightAt(t)-p.tunnelLightDrop));
        light.heading=Degrees(std::atan2(tangent.y,tangent.x))+p.tunnelLightTurn;
        light.pitch=Degrees(std::atan2(tangent.z,Length(Horizontal(tangent))))+p.tunnelLightPitch;
        light.roll=Degrees(s.bank)+p.tunnelLightRoll;
        light.lamp=light.position;light.color=p.lampColor;light.radius=p.lampRadius;light.strength=p.lampStrength;
        out.push_back(std::move(light));
    }
}

// The vertex colours: the ambient of the piece's road, plus the light of
// every lamp in reach, falling off smoothly to nothing at its radius. Alpha
// is 0x82, as on every shipped road surface.
void LightPieces(std::vector<MeshPiece>& pieces, const std::vector<Pole>& poles,
                 const std::function<const RoadProfile*(const MeshPiece&)>& profileOf,
                 const Network::LightSources* sources) {
    for (MeshPiece& piece : pieces) {
        const RoadProfile* profile = profileOf(piece);
        const u32 ambient = profile ? profile->ambient : 0x383C42;
        const Aabb box = piece.Bounds();
        const auto reaching = [&](const std::vector<Pole>& list) {
            std::vector<const Pole*> out;
            for (const Pole& pole : list) {
                const float r = pole.radius;
                if (pole.strength <= 0.0f || pole.lamp.x + r < box.min.x || pole.lamp.x - r > box.max.x ||
                    pole.lamp.y + r < box.min.y || pole.lamp.y - r > box.max.y)
                    continue;
                out.push_back(&pole);
            }
            return out;
        };
        const std::vector<const Pole*> nearbyPoles = reaching(poles);
        const std::vector<const Pole*> gameLamps = sources ? reaching(sources->lamps) : std::vector<const Pole*>{};
        for (MeshGroup& group : piece.groups)
            for (MeshVertex& v : group.vertices) {
                // The light the game baked into its own ground under this
                // point, when there is ground of its there: its street lights
                // are in it already. Elsewhere the night ambient, and the
                // game's street lights in reach.
                u32 base = ambient;
                const bool sampled = sources && sources->sample && sources->sample(v.position, base);
                if(sampled) {
                    u32 adjusted=0;for(int shift:{0,8,16})adjusted|=u32(std::min(255u,((base>>shift)&255)*((ambient>>shift)&255)/128))<<shift;
                    base=adjusted;
                }
                float c[3] = { (float)((base >> 16) & 0xFF), (float)((base >> 8) & 0xFF), (float)(base & 0xFF) };
                std::vector<const Pole*> lights = nearbyPoles;
                if (!sampled) lights.insert(lights.end(), gameLamps.begin(), gameLamps.end());
                // Lamps combine like light on a screen, never past their own
                // colour: under one the road reaches about 0xB0 as the game's
                // do, and overlapping pools do not burn out to white.
                for (const Pole* pole : lights) {
                    const float dx = v.position.x - pole->lamp.x, dy = v.position.y - pole->lamp.y;
                    const float dz=v.position.z-pole->lamp.z;
                    const float d2 = (dx * dx + dy * dy+dz*dz) / (pole->radius * pole->radius);
                    if (d2 >= 1.0f) continue;
                    const float fall = 1.0f - d2;
                    const float f = std::min(1.0f, fall * fall * fall * pole->strength * 0.6f);
                    const float lamp[3] = { (float)((pole->color >> 16) & 0xFF), (float)((pole->color >> 8) & 0xFF),
                                            (float)(pole->color & 0xFF) };
                    for (int k = 0; k < 3; ++k)
                        if (lamp[k] > c[k]) c[k] += (lamp[k] - c[k]) * f;
                }
                u32 out = 0x82000000u;
                for (int k = 0; k < 3; ++k)
                    out |= (u32)std::clamp((int)std::lround(c[k]), 0, 255) << (16 - 8 * k);
                v.color = out;
            }
    }
}

// ---- a junction made of the game's faces ------------------------------------

namespace {

struct FaceCorner {
    Vec3 p;
    Vec2 uv;
};

bool IsRoadSurface(const std::string& t) { return t.rfind("RDP_", 0) == 0; }
bool IsWalkSurface(const std::string& t) {
    return t.find("SIDEWALK") != std::string::npos || t.find("CURB") != std::string::npos ||
           t.find("KERB") != std::string::npos;
}

float PlanArea(const Vec3& a, const Vec3& b, const Vec3& c) {
    return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
}

// A line in plan that pieces are cut along: f(p) = (p - a) . n. Only pieces
// overlapping `box` (when set) are cut by it.
struct SplitLine {
    Vec2 a, n;
    bool bounded = false;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float At(const Vec3& p) const { return (p.x - a.x) * n.x + (p.y - a.y) * n.y; }
};

SplitLine LineThrough(const Vec3& p, const Vec3& q) {
    SplitLine l;
    l.a = { p.x, p.y };
    const Vec3 d = HorizontalDirection(q - p);
    l.n = { d.y, -d.x };
    return l;
}

void SplitBy(const std::vector<FaceCorner>& poly, const SplitLine& line, std::vector<std::vector<FaceCorner>>& out) {
    constexpr float kEpsilon = 1e-4f;
    if (line.bounded) {
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (const FaceCorner& c : poly) {
            x0 = std::min(x0, c.p.x); y0 = std::min(y0, c.p.y);
            x1 = std::max(x1, c.p.x); y1 = std::max(y1, c.p.y);
        }
        if (x1 < line.x0 || x0 > line.x1 || y1 < line.y0 || y0 > line.y1) { out.push_back(poly); return; }
    }
    std::vector<float> f(poly.size());
    bool plus = false, minus = false;
    for (size_t i = 0; i < poly.size(); ++i) {
        f[i] = line.At(poly[i].p);
        if (std::fabs(f[i]) < kEpsilon) f[i] = 0.0f;
        plus |= f[i] > 0.0f;
        minus |= f[i] < 0.0f;
    }
    if (!plus || !minus) { out.push_back(poly); return; }
    std::vector<FaceCorner> a, b;
    for (size_t i = 0; i < poly.size(); ++i) {
        const size_t k = (i + 1) % poly.size();
        if (f[i] >= 0.0f) a.push_back(poly[i]);
        if (f[i] <= 0.0f) b.push_back(poly[i]);
        if ((f[i] > 0.0f && f[k] < 0.0f) || (f[i] < 0.0f && f[k] > 0.0f)) {
            const float t = f[i] / (f[i] - f[k]);
            FaceCorner c;
            c.p = poly[i].p + (poly[k].p - poly[i].p) * t;
            c.uv = { poly[i].uv.x + (poly[k].uv.x - poly[i].uv.x) * t, poly[i].uv.y + (poly[k].uv.y - poly[i].uv.y) * t };
            a.push_back(c);
            b.push_back(c);
        }
    }
    if (a.size() >= 3) out.push_back(std::move(a));
    if (b.size() >= 3) out.push_back(std::move(b));
}

bool InTriangle2(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c, float slack = 1e-4f) {
    const float d1 = PlanArea(a, b, p), d2 = PlanArea(b, c, p), d3 = PlanArea(c, a, p);
    const bool negative = d1 < -slack || d2 < -slack || d3 < -slack;
    const bool positive = d1 > slack || d2 > slack || d3 > slack;
    return !(negative && positive);
}

} // namespace

void BuildFaceJunction(const FaceJunction& j, const Vec3& node, const Vec3& into, const RoadProfile& profile,
                       MeshPiece& piece) {
    if (j.faces.empty()) return;
    const Vec3 u = HorizontalDirection(into);
    const Vec3 r = RightOf(u);
    const float hr = profile.HalfRoad(), hw = profile.HalfWidth();
    const auto along = [&](const Vec3& q) { return (q.x - node.x) * u.x + (q.y - node.y) * u.y; };
    const auto lat = [&](const Vec3& q) { return (q.x - node.x) * r.x + (q.y - node.y) * r.y; };
    const u32 color = Grey(0.5f);   // lit afterwards
    const Vec3 up{ 0.0f, 0.0f, 1.0f };

    // The chosen face under a point, and the game's height there.
    const auto faceAt = [&](const Vec3& q, float* height) -> const GameFace* {
        const GameFace* best = nullptr;
        float gap = 1e30f;
        for (const GameFace& f : j.faces) {
            const float d = PlanArea(f.p[0], f.p[1], f.p[2]);
            if (std::fabs(d) < 1e-3f || !InTriangle2(q, f.p[0], f.p[1], f.p[2])) continue;
            const float l1 = PlanArea(f.p[1], f.p[2], q) / d, l2 = PlanArea(f.p[2], f.p[0], q) / d;
            const float z = f.p[0].z * l1 + f.p[1].z * l2 + f.p[2].z * (1.0f - l1 - l2);
            if (std::fabs(z - q.z) < gap) { gap = std::fabs(z - q.z); best = &f; if (height) *height = z; }
        }
        return best;
    };

    // The game's road height: a plane through the corners of its road faces.
    double s[4][4] = {};
    size_t samples = 0;
    float meanZ = 0.0f;
    for (const GameFace& f : j.faces) {
        if (!IsRoadSurface(f.texture) || std::fabs(PlanArea(f.p[0], f.p[1], f.p[2])) < 1e-3f) continue;
        for (const Vec3& q : f.p) {
            const double row[4] = { 1.0, q.x - node.x, q.y - node.y, q.z };
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 4; ++b) s[a][b] += row[a] * row[b];
            meanZ += q.z;
            ++samples;
        }
    }
    double plane[3] = { samples ? meanZ / samples : node.z, 0.0, 0.0 };
    if (samples >= 3) {
        // Gauss-Jordan on the 3x3 normal equations.
        double m[3][4];
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 4; ++b) m[a][b] = s[a][b];
        bool ok = true;
        for (int c = 0; c < 3 && ok; ++c) {
            int pivot = c;
            for (int a = c + 1; a < 3; ++a)
                if (std::fabs(m[a][c]) > std::fabs(m[pivot][c])) pivot = a;
            if (std::fabs(m[pivot][c]) < 1e-9) { ok = false; break; }
            for (int b = 0; b < 4; ++b) std::swap(m[c][b], m[pivot][b]);
            for (int a = 0; a < 3; ++a) {
                if (a == c) continue;
                const double k = m[a][c] / m[c][c];
                for (int b = 0; b < 4; ++b) m[a][b] -= k * m[c][b];
            }
        }
        if (ok)
            for (int a = 0; a < 3; ++a) plane[a] = m[a][3] / m[a][a];
    }
    const auto gameZ = [&](const Vec3& q) {
        return (float)(plane[0] + plane[1] * (q.x - node.x) + plane[2] * (q.y - node.y));
    };

    // Where each of the new road's kerb lines reaches the game's road.
    float reach[2] = { -1.0f, -1.0f };
    float furthest = 0.0f;
    for (const GameFace& f : j.faces)
        for (const Vec3& q : f.p) furthest = std::max(furthest, along(q));
    for (int k = 0; k < 2; ++k) {
        const float side = k ? 1.0f : -1.0f;
        for (float a = 0.0f; a <= std::max(furthest, 1.0f); a += 0.1f) {
            Vec3 q = node + u * a + r * (side * hr);
            q.z = gameZ(q);
            const GameFace* f = faceAt(q, nullptr);
            if (f && IsRoadSurface(f->texture)) { reach[k] = a; break; }
        }
        if (reach[k] < 0.0f) reach[k] = furthest;
    }
    const float depth = std::max(reach[0], reach[1]) + 0.5f;

    // From the game's road up to the node, the road surface eases to the
    // node's own height, so the new road starts where its end is.
    // It is the game's own height by where the game's road begins, so the
    // new surface meets the game's road faces without a step.
    const float offset = node.z - gameZ(node);
    const float ease = std::min(reach[0], reach[1]);
    const auto roadZ = [&](const Vec3& q) {
        const float w = ease > 0.01f ? std::clamp(1.0f - along(q) / ease, 0.0f, 1.0f) : 0.0f;
        return gameZ(q) + offset * w;
    };

    // The corner kerbs: arcs from the new road's kerb lines round onto the
    // game's, fanned from the corner they cut off.
    struct Fillet {
        int k = 0;                     // the side: 0 left, 1 right
        Vec3 corner, centre;
        float radius = 0.0f, a1 = 0.0f, sweep = 0.0f;
        std::vector<Vec3> arc;
    };
    // Along each of the new road's kerbs, where the straight part ends and
    // the curve begins.
    float straight[2] = { reach[0], reach[1] };
    const float walk = std::max(0.0f, hw - hr);
    std::vector<Fillet> fillets;
    std::vector<SplitLine> lines;
    const auto bandLine = [&](const Vec3& p, const Vec3& n) {
        SplitLine l;
        l.a = { p.x, p.y };
        l.n = { n.x, n.y };
        lines.push_back(l);
    };
    bandLine(node + r * hr, r);
    bandLine(node - r * hr, r);
    bandLine(node + r * hw, r);
    bandLine(node - r * hw, r);
    bandLine(node, u);
    bandLine(node + u * depth, u);
    for (int k = 0; k < 2; ++k) {
        const float side = k ? 1.0f : -1.0f;
        Vec3 g = HorizontalDirection(j.gameForward, r);
        if (Dot(g, r * side) < 0.0f) g = g * -1.0f;
        if (std::fabs(Dot(g, u)) > 0.97f) g = r * side;
        const Vec3 back = u * -1.0f;
        const float theta = std::acos(std::clamp(Dot(back, g), -1.0f, 1.0f));
        if (theta < 0.2f || theta > 2.9f || j.fillet < 0.05f) continue;
        float radius = j.fillet;
        float t = radius / std::tan(theta * 0.5f);
        if (t > reach[k] * 0.9f) {
            t = reach[k] * 0.9f;
            radius = t * std::tan(theta * 0.5f);
        }
        if (t < 0.1f) continue;
        Fillet fl;
        fl.k = k;
        fl.corner = node + u * reach[k] + r * (side * hr);
        const Vec3 t1 = fl.corner + back * t, t2 = fl.corner + g * t;
        const Vec3 bisector = HorizontalDirection(back + g, r);
        const Vec3 centre = fl.corner + bisector * (radius / std::sin(theta * 0.5f));
        float a1 = std::atan2(t1.y - centre.y, t1.x - centre.x), a2 = std::atan2(t2.y - centre.y, t2.x - centre.x);
        float sweep = a2 - a1;
        while (sweep > 3.14159265f) sweep -= 6.2831853f;
        while (sweep < -3.14159265f) sweep += 6.2831853f;
        fl.centre = centre;
        fl.radius = radius;
        fl.a1 = a1;
        fl.sweep = sweep;
        straight[k] = reach[k] - t;
        constexpr int kSteps = 6;
        for (int i = 0; i <= kSteps; ++i) {
            const float a = a1 + sweep * i / kSteps;
            fl.arc.push_back({ centre.x + radius * std::cos(a), centre.y + radius * std::sin(a), 0.0f });
        }
        // The new road's sidewalk carried round the curve: the band between
        // the arc and one a sidewalk's width further in.
        const float inner = radius - walk;
        std::vector<Vec3> innerArc;
        if (walk > 0.01f && inner > 0.05f)
            for (int i = 0; i <= kSteps; ++i) {
                const float a = a1 + sweep * i / kSteps;
                innerArc.push_back({ centre.x + inner * std::cos(a), centre.y + inner * std::sin(a), 0.0f });
            }
        float x0 = std::min(fl.corner.x, centre.x), y0 = std::min(fl.corner.y, centre.y);
        float x1 = std::max(fl.corner.x, centre.x), y1 = std::max(fl.corner.y, centre.y);
        for (const Vec3& p : fl.arc) {
            x0 = std::min(x0, p.x); y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x); y1 = std::max(y1, p.y);
        }
        const auto bounded = [&](SplitLine l) {
            l.bounded = true;
            l.x0 = x0 - 0.05f; l.y0 = y0 - 0.05f; l.x1 = x1 + 0.05f; l.y1 = y1 + 0.05f;
            lines.push_back(l);
        };
        bounded(LineThrough(fl.corner, t2));                       // the game's kerb line
        for (int i = 0; i < kSteps; ++i) bounded(LineThrough(fl.arc[i], fl.arc[i + 1]));   // the chords
        for (int i = 1; i < kSteps; ++i) bounded(LineThrough(fl.corner, fl.arc[i]));        // the spokes
        if (walk > 0.01f) {
            // Where the curve's sidewalk begins and ends, and its inner edge.
            bounded(LineThrough(centre, t1));
            bounded(LineThrough(centre, t2));
            for (int i = 1; i < kSteps; ++i) bounded(LineThrough(centre, fl.arc[i]));
            for (size_t i = 0; i + 1 < innerArc.size(); ++i) bounded(LineThrough(innerArc[i], innerArc[i + 1]));
            bandLine(t1, u);    // the straight sidewalk ends where the curve begins
        }
        fillets.push_back(std::move(fl));
    }

    const auto inFillet = [&](const Vec3& q) {
        for (const Fillet& fl : fillets)
            for (size_t i = 0; i + 1 < fl.arc.size(); ++i)
                if (InTriangle2(q, fl.corner, fl.arc[i], fl.arc[i + 1], 1e-5f)) return true;
        return false;
    };
    const auto inBand = [&](const Vec3& q) {
        const float a = along(q);
        return a >= 0.0f && a <= depth && std::fabs(lat(q)) <= hr;
    };
    const auto underRoad = [&](const Vec3& q) { return along(q) < 0.0f && std::fabs(lat(q)) <= hw; };
    const auto converted = [&](const Vec3& q, const std::string& texture) {
        return !IsRoadSurface(texture) && (inBand(q) || inFillet(q));
    };

    // The new road's sidewalk, as a procedural junction lays it: on along its
    // kerbs from the node, round the curves and onto the game's kerb, the
    // texture across it from the kerb (u) and along it (v). Where a point is
    // in it, `run` and `across` say where.
    struct WalkSpot { int k = -1; bool curve = false; const Fillet* fillet = nullptr; };
    const auto walkAt = [&](const Vec3& q) {
        WalkSpot spot;
        if (walk <= 0.01f) return spot;
        const float a = along(q), l = lat(q);
        const int k = l >= 0.0f ? 1 : 0;
        if (a >= 0.0f && a <= straight[k] + 1e-4f && std::fabs(l) >= hr - 1e-4f && std::fabs(l) <= hw + 1e-4f) {
            spot.k = k;
            return spot;
        }
        for (const Fillet& fl : fillets) {
            const float dx = q.x - fl.centre.x, dy = q.y - fl.centre.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d > fl.radius + 1e-3f || d < fl.radius - walk - 1e-3f) continue;
            float angle = std::atan2(dy, dx) - fl.a1;
            while (angle > 3.14159265f) angle -= 6.2831853f;
            while (angle < -3.14159265f) angle += 6.2831853f;
            if (angle * fl.sweep < -1e-4f || std::fabs(angle) > std::fabs(fl.sweep) + 1e-4f) continue;
            spot.k = fl.k;
            spot.curve = true;
            spot.fillet = &fl;
            return spot;
        }
        return spot;
    };
    const auto walkUv = [&](const WalkSpot& spot, const Vec3& q) {
        float run = 0.0f, across = 0.0f;
        if (!spot.curve) {
            run = along(q);
            across = std::fabs(lat(q)) - hr;
        } else {
            const Fillet& fl = *spot.fillet;
            const float dx = q.x - fl.centre.x, dy = q.y - fl.centre.y;
            float angle = std::atan2(dy, dx) - fl.a1;
            while (angle > 3.14159265f) angle -= 6.2831853f;
            while (angle < -3.14159265f) angle += 6.2831853f;
            run = straight[fl.k] + std::fabs(angle) * fl.radius;
            across = fl.radius - std::sqrt(dx * dx + dy * dy);
        }
        const float tile = std::max(0.5f, profile.textureLength);
        return Vec2{ std::clamp(across / std::max(0.01f, walk), 0.0f, 1.0f), run / tile };
    };

    // The junction's own surface, as on every procedural junction.
    const std::string asphalt = "RDP_INTERSECTMIDTILE";
    const auto asphaltUv = [&](const Vec3& q) { return Vec2{ q.x / kJunctionTile, q.y / kJunctionTile }; };
    const auto fanUp = [&](MeshGroup& g, const std::vector<MeshVertex>& ring) {
        const u32 base = (u32)g.vertices.size();
        for (const MeshVertex& v : ring) g.vertices.push_back(v);
        for (size_t k = 1; k + 1 < ring.size(); ++k) {
            const Vec3 n = Cross(ring[k].position - ring[0].position, ring[k + 1].position - ring[0].position);
            if (Length(n) < 1e-7f) continue;
            g.indices.push_back(base);
            if (n.z >= 0.0f) { g.indices.push_back(base + (u32)k); g.indices.push_back(base + (u32)k + 1); }
            else { g.indices.push_back(base + (u32)k + 1); g.indices.push_back(base + (u32)k); }
        }
    };

    for (const GameFace& f : j.faces) {
        const Vec3 middle = (f.p[0] + f.p[1] + f.p[2]) * (1.0f / 3.0f);
        if (std::fabs(PlanArea(f.p[0], f.p[1], f.p[2])) < 1e-3f) {
            // Standing up (a kerb): cut along the same lines, gone where the
            // new road goes through, the rest back as it was, both ways
            // round, with its wall.
            (void)middle;
            std::vector<std::vector<FaceCorner>> parts{ { { f.p[0], f.uv[0] }, { f.p[1], f.uv[1] }, { f.p[2], f.uv[2] } } };
            for (const SplitLine& line : lines) {
                std::vector<std::vector<FaceCorner>> next;
                for (const auto& poly : parts) SplitBy(poly, line, next);
                parts = std::move(next);
            }
            const Vec3 n = HorizontalDirection(Cross(f.p[1] - f.p[0], f.p[2] - f.p[0]), r);
            for (const auto& poly : parts) {
                Vec3 c{};
                for (const FaceCorner& k : poly) c = c + k.p;
                c = c * (1.0f / poly.size());
                if (underRoad(c) || inBand(c) || inFillet(c)) continue;
                MeshGroup& g = piece.Group(f.texture);
                const u32 base = (u32)g.vertices.size();
                for (const FaceCorner& k : poly) g.vertices.push_back(Vertex(k.p, n, k.uv.x, k.uv.y, color));
                for (u32 k = 1; k + 1 < (u32)poly.size(); ++k)
                    for (u32 i : { 0u, k, k + 1, 0u, k + 1, k }) g.indices.push_back(base + i);
                // Its foot, end to end, and how high it stands.
                float low = 1e30f, high = -1e30f;
                for (const FaceCorner& k : poly) { low = std::min(low, k.p.z); high = std::max(high, k.p.z); }
                if (high - low <= 0.03f) continue;
                const Vec3 axis = HorizontalDirection(f.p[1] - f.p[0], f.p[2] - f.p[0]);
                Vec3 first = poly[0].p, last = poly[0].p;
                for (const FaceCorner& k : poly) {
                    if (Dot(k.p, axis) < Dot(first, axis)) first = k.p;
                    if (Dot(k.p, axis) > Dot(last, axis)) last = k.p;
                }
                if (Length(Vec3{ last.x - first.x, last.y - first.y, 0.0f }) < 0.05f) continue;
                CollisionWall wall;
                wall.points = { { first.x, first.y, low }, { last.x, last.y, low } };
                wall.barrier = false;
                wall.height = high - low;
                wall.surface = kSurfaceSidewalk;
                piece.walls.push_back(std::move(wall));
            }
            continue;
        }

        std::vector<std::vector<FaceCorner>> pieces{ { { f.p[0], f.uv[0] }, { f.p[1], f.uv[1] }, { f.p[2], f.uv[2] } } };
        for (const SplitLine& line : lines) {
            std::vector<std::vector<FaceCorner>> next;
            for (const auto& poly : pieces) SplitBy(poly, line, next);
            pieces = std::move(next);
        }
        const Vec3 faceNormal = [&] {
            Vec3 n = Cross(f.p[1] - f.p[0], f.p[2] - f.p[0]);
            if (n.z < 0.0f) n = n * -1.0f;
            const float l = Length(n);
            return l > 1e-6f ? n * (1.0f / l) : up;
        }();

        for (const auto& poly : pieces) {
            Vec3 c{};
            for (const FaceCorner& k : poly) c = c + k.p;
            c = c * (1.0f / poly.size());
            if (underRoad(c)) continue;      // the new road lies there
            CollisionArea area;
            std::vector<MeshVertex> ring;
            if (!converted(c, f.texture)) {
                // The new road's sidewalk where it runs, at the game's own
                // height; elsewhere as the game had it.
                const WalkSpot spot = IsRoadSurface(f.texture) ? WalkSpot{} : walkAt(c);
                for (const FaceCorner& k : poly) {
                    const Vec2 t = spot.k >= 0 ? RotatedUv(walkUv(spot, k.p), profile.sidewalkQuarterTurns) : k.uv;
                    ring.push_back(Vertex(k.p, faceNormal, t.x, t.y, color));
                    area.outline.push_back(k.p);
                }
                fanUp(piece.Group(spot.k >= 0 ? profile.sidewalkTexture : f.texture), ring);
                area.surface = IsRoadSurface(f.texture) ? kSurfaceRoad : kSurfaceSidewalk;
                piece.areas.push_back(std::move(area));
                continue;
            }
            // In the new road's way: road surface at the road's height.
            for (const FaceCorner& k : poly) {
                const Vec3 q{ k.p.x, k.p.y, roadZ(k.p) };
                const Vec2 t = asphaltUv(q);
                ring.push_back(Vertex(q, up, t.x, t.y, color));
                area.outline.push_back(q);
            }
            fanUp(piece.Group(asphalt), ring);
            area.surface = kSurfaceRoad;
            piece.areas.push_back(std::move(area));

            // A kerb on each edge where what is beyond stays higher.
            for (size_t i = 0; i < poly.size(); ++i) {
                const FaceCorner& a = poly[i];
                const FaceCorner& b = poly[(i + 1) % poly.size()];
                const float za = roadZ(a.p), zb = roadZ(b.p);
                const float ha = a.p.z - za, hb = b.p.z - zb;
                if (std::max(ha, hb) < 0.04f) continue;
                const Vec3 m = (a.p + b.p) * 0.5f;
                Vec3 out = HorizontalDirection(Vec3{ b.p.y - a.p.y, a.p.x - b.p.x, 0.0f }, r);
                if (Dot(c - m, out) > 0.0f) out = out * -1.0f;
                Vec3 q = m + out * 0.02f;
                float h = m.z;
                const GameFace* beyond = faceAt(q, &h);
                bool low = false;
                if (beyond) low = IsRoadSurface(beyond->texture) || underRoad(q) || inBand(q) || inFillet(q);
                else low = underRoad(q);
                if (low) continue;
                const Vec3 face = out * -1.0f;     // the kerb faces the road
                const Vec3 a0{ a.p.x, a.p.y, za }, b0{ b.p.x, b.p.y, zb };
                const WalkSpot spot = beyond ? walkAt(q) : WalkSpot{};
                if (spot.k >= 0) {
                    // The sidewalk's own kerb, as a procedural junction's.
                    MeshGroup& g = piece.Group(profile.sidewalkTexture);
                    const float kerbU = std::clamp(std::max(ha, hb) / std::max(0.01f, walk), 0.0f, 1.0f);
                    const float va = walkUv(spot, a.p).y, vb = walkUv(spot, b.p).y;
                    AddQuad(g, Vertex(a0, face, 0, va, color), Vertex(a.p, face, kerbU, va, color),
                            Vertex(b.p, face, kerbU, vb, color), Vertex(b0, face, 0, vb, color), face, profile.sidewalkQuarterTurns);
                } else {
                    MeshGroup& g = piece.Group(f.texture);
                    AddQuad(g, Vertex(a0, face, a.uv.x, a.uv.y + 0.02f, color), Vertex(a.p, face, a.uv.x, a.uv.y, color),
                            Vertex(b.p, face, b.uv.x, b.uv.y, color), Vertex(b0, face, b.uv.x, b.uv.y + 0.02f, color), face);
                }
                CollisionWall kerb;
                kerb.points = { a0, b0 };
                kerb.barrier = false;
                kerb.height = std::max(ha, hb);
                kerb.surface = kSurfaceSidewalk;
                piece.walls.push_back(std::move(kerb));
            }
        }
    }
}

// The box of a junction made into one of the game's roads, in the box's own
// terms: `a` along the game's road, `y` across it towards the new road.
void BuildGameJunction(const GameJunction& j, float mouthHalf, float branchWalk, MeshPiece& piece) {
    const float L = j.HalfLength(mouthHalf, branchWalk);
    const float half = j.halfRoad, wn = j.walkNear, wf = j.walkFar, h = j.walkHeight;
    const u32 color = Grey(0.5f);   // lit afterwards
    const Vec3 up{ 0.0f, 0.0f, 1.0f };
    const auto P = [&](float a, float y, float lift = 0.0f) { return j.At(a, y, L, lift); };
    const auto walkUv = [&](const UvMap& map, const Vec3& p, float a, float y) {
        if (map.valid) return map.At(p);
        return Vec2{ y / std::max(0.5f, wn + wf) , a / 8.0f };
    };
    const auto faceUp = [&](MeshGroup& g, const std::vector<Vec3>& fan, const std::vector<Vec2>& uvs) {
        // A fan from fan[0], each triangle turned to face up.
        const u32 base = (u32)g.vertices.size();
        for (size_t k = 0; k < fan.size(); ++k) g.vertices.push_back(Vertex(fan[k], up, uvs[k].x, uvs[k].y, color));
        for (size_t k = 1; k + 1 < fan.size(); ++k) {
            const Vec3 n = Cross(fan[k] - fan[0], fan[k + 1] - fan[0]);
            if (Length(n) < 1e-5f) continue;
            g.indices.push_back(base);
            if (n.z >= 0.0f) { g.indices.push_back(base + (u32)k); g.indices.push_back(base + (u32)k + 1); }
            else { g.indices.push_back(base + (u32)k + 1); g.indices.push_back(base + (u32)k); }
        }
    };

    // The junction surface: kerb to kerb across the game's road, and out
    // into the mouth of the new road between the curving kerbs.
    std::vector<Vec2> outline;   // (a, y)
    outline.push_back({ -L, -half });
    outline.push_back({ L, -half });
    outline.push_back({ L, half });
    std::vector<std::vector<Vec2>> corners(2);
    for (int s = 1; s >= -1; s -= 2) {
        // The kerb from the game's road edge round to the new road's edge.
        const Vec2 start{ s * L, half }, end{ s * mouthHalf, half + wn }, control{ s * mouthHalf, half };
        std::vector<Vec2>& curve = corners[s > 0 ? 0 : 1];
        const int steps = 10;
        for (int k = 0; k <= steps; ++k) {
            const float t = (float)k / steps, u = 1.0f - t;
            curve.push_back({ start.x * u * u + control.x * 2 * u * t + end.x * t * t,
                              start.y * u * u + control.y * 2 * u * t + end.y * t * t });
        }
        if (s > 0) {
            for (size_t k = 1; k < curve.size(); ++k) outline.push_back(curve[k]);
        } else {
            for (size_t k = 0; k < curve.size(); ++k) outline.push_back(curve[curve.size() - 1 - k]);
        }
    }
    {
        MeshGroup& g = piece.Group("RDP_INTERSECTMIDTILE");
        std::vector<Vec3> fan{ P(0.0f, 0.0f) };
        std::vector<Vec2> uvs{ { 0.0f, 0.0f } };
        for (const Vec2& o : outline) {
            fan.push_back(P(o.x, o.y));
            uvs.push_back({ o.y / 16.0f, o.x / 16.0f });
        }
        fan.push_back(fan[1]);
        uvs.push_back(uvs[1]);
        faceUp(g, fan, uvs);
        CollisionArea area;
        for (const Vec2& o : outline) area.outline.push_back(P(o.x, o.y));
        area.surface = kSurfaceRoad;
        piece.areas.push_back(std::move(area));
    }

    // Pedestrian crossings across the game's road, either side of the junction:
    // the game's stripes, laid a hair over the junction surface.
    if (j.crosswalks) {
        MeshGroup& g = piece.Group(kCrosswalkTexture);
        const float depth = std::min(kCrosswalkDepth, L - mouthHalf - 0.5f);
        for (int s = -1; s <= 1; s += 2) {
            if (depth < 1.0f) break;
            const float a0 = s * (L - depth), a1 = s * L;
            const Vec3 p00 = P(a0, -half, 0.03f), p01 = P(a0, half, 0.03f);
            const Vec3 p11 = P(a1, half, 0.03f), p10 = P(a1, -half, 0.03f);
            const float u0 = -half / kCrosswalkTile, u1 = half / kCrosswalkTile;
            AddQuad(g, Vertex(p00, up, u0, 0, color), Vertex(p01, up, u1, 0, color), Vertex(p11, up, u1, 1, color),
                    Vertex(p10, up, u0, 1, color), up);
        }
    }

    // The far sidewalk, straight on, and its kerb.
    if (wf > 0.01f && !j.walkTextureFar.empty()) {
        MeshGroup& g = piece.Group(j.walkTextureFar);
        const int steps = std::max(2, (int)std::ceil(2.0f * L / 2.0f));
        CollisionStrip top;
        std::vector<Vec3> kerbLine;
        for (int k = 0; k < steps; ++k) {
            const float a0 = -L + 2.0f * L * k / steps, a1 = -L + 2.0f * L * (k + 1) / steps;
            const Vec3 i0 = P(a0, -half, h), o0 = P(a0, -half - wf, h), o1 = P(a1, -half - wf, h), i1 = P(a1, -half, h);
            const Vec2 ui0 = walkUv(j.uvFar, i0, a0, 0), uo0 = walkUv(j.uvFar, o0, a0, wf);
            const Vec2 uo1 = walkUv(j.uvFar, o1, a1, wf), ui1 = walkUv(j.uvFar, i1, a1, 0);
            AddQuad(g, Vertex(i0, up, ui0.x, ui0.y, color), Vertex(o0, up, uo0.x, uo0.y, color),
                    Vertex(o1, up, uo1.x, uo1.y, color), Vertex(i1, up, ui1.x, ui1.y, color), up);
            const Vec3 face = j.Out();     // the kerb faces the road
            const Vec3 b0 = P(a0, -half), b1 = P(a1, -half);
            AddQuad(g, Vertex(b0, face, ui0.x, ui0.y, color), Vertex(i0, face, ui0.x, ui0.y + 0.02f, color),
                    Vertex(i1, face, ui1.x, ui1.y + 0.02f, color), Vertex(b1, face, ui1.x, ui1.y, color), face);
            if (k == 0) { top.left.push_back(o0); top.right.push_back(i0); kerbLine.push_back(b0); }
            top.left.push_back(o1);
            top.right.push_back(i1);
            kerbLine.push_back(b1);
        }
        top.surface = kSurfaceSidewalk;
        piece.strips.push_back(std::move(top));
        CollisionWall kerb;
        kerb.points = std::move(kerbLine);
        kerb.barrier = false;
        kerb.height = h;
        kerb.surface = kSurfaceSidewalk;
        piece.walls.push_back(std::move(kerb));
    }

    // The near corners: the sidewalk between the curving kerb and the cut's
    // straight edges, fanned from the corner of the box.
    if (wn > 0.01f && !j.walkTextureNear.empty()) {
        MeshGroup& g = piece.Group(j.walkTextureNear);
        for (int s = 1; s >= -1; s -= 2) {
            const std::vector<Vec2>& curve = corners[s > 0 ? 0 : 1];
            std::vector<Vec2> ring{ { s * L, half + wn } };            // the box's corner
            for (const Vec2& c : curve) ring.push_back(c);
            std::vector<Vec3> fan;
            std::vector<Vec2> uvs;
            CollisionArea area;
            for (const Vec2& r : ring) {
                const Vec3 p = P(r.x, r.y, h);
                fan.push_back(p);
                uvs.push_back(walkUv(j.uvNear, p, r.x, r.y - half));
                area.outline.push_back(p);
            }
            faceUp(g, fan, uvs);
            area.surface = kSurfaceSidewalk;
            piece.areas.push_back(std::move(area));
            // The kerb face along the curve, facing the road.
            CollisionWall kerb;
            kerb.barrier = false;
            kerb.height = h;
            kerb.surface = kSurfaceSidewalk;
            for (size_t k = 0; k + 1 < curve.size(); ++k) {
                const Vec3 a0 = P(curve[k].x, curve[k].y), a1 = P(curve[k + 1].x, curve[k + 1].y);
                const Vec3 t0 = P(curve[k].x, curve[k].y, h), t1 = P(curve[k + 1].x, curve[k + 1].y, h);
                const Vec3 mid = (a0 + a1) * 0.5f;
                Vec3 n = HorizontalDirection(Cross(a1 - a0, up), up);
                if (Dot(n, P(0.0f, 0.0f) - mid) < 0.0f) n = n * -1.0f;
                const Vec2 u0 = walkUv(j.uvNear, t0, curve[k].x, 0), u1 = walkUv(j.uvNear, t1, curve[k + 1].x, 0);
                AddQuad(g, Vertex(a0, n, u0.x, u0.y, color), Vertex(t0, n, u0.x, u0.y + 0.02f, color),
                        Vertex(t1, n, u1.x, u1.y + 0.02f, color), Vertex(a1, n, u1.x, u1.y, color), n);
                if (k == 0) kerb.points.push_back(a0);
                kerb.points.push_back(a1);
            }
            piece.walls.push_back(std::move(kerb));
        }
    }
}

Vec3 Quadratic(const Vec3& a, const Vec3& control, const Vec3& b, float t) {
    const float s = 1.0f - t;
    return a * (s * s) + control * (2.0f * s * t) + b * (t * t);
}

// Where two horizontal lines cross: a + da*s = b + db*u. False when parallel.
bool CrossLines(const Vec3& a, const Vec3& da, const Vec3& b, const Vec3& db, float& s, float& u) {
    const float det = da.x * (-db.y) - da.y * (-db.x);
    if (std::fabs(det) < 1e-4f) return false;
    const Vec3 d = b - a;
    s = (d.x * (-db.y) - d.y * (-db.x)) / det;
    u = (da.x * d.y - da.y * d.x) / det;
    return true;
}

struct JunctionEnd {
    u32   segment = 0;
    bool  atStart = true;     // the segment's node a is the junction
    Vec3  direction;          // leaving the junction, horizontal
    float angle = 0.0f;
    float trimT = 0.0f;
    Station station;          // the cross-section where the road stops
    bool  hasStation = false;
};

std::vector<JunctionEnd> JunctionEnds(const Network& network, const Node& node) {
    auto around = network.SegmentsAt(node.id);
    around.erase(std::remove_if(around.begin(), around.end(), [&](u32 id) { return network.FindSegment(id)->routeOnly; }),
                 around.end());
    if (around.size() < 3) return {};

    std::vector<JunctionEnd> ends;
    float widest = 0.0f;
    for (u32 id : around) {
        const Segment& s = *network.FindSegment(id);
        const Curve curve = network.CurveOf(s);
        JunctionEnd end;
        end.segment = id;
        end.atStart = s.a == node.id;
        end.direction = HorizontalDirection(end.atStart ? curve.Tangent(0.0f) : curve.Tangent(1.0f) * -1.0f);
        end.angle = std::atan2(end.direction.y, end.direction.x);
        widest = std::max(widest, s.WidthAt(end.atStart ? 0.0f : 1.0f) * 0.5f + s.profile.sidewalkWidth);
        ends.push_back(end);
    }
    std::sort(ends.begin(), ends.end(), [](const JunctionEnd& x, const JunctionEnd& y) { return x.angle < y.angle; });
    const bool highway=network.HighwayJunction(node.id);
    size_t gore=0;float closest=-2;
    if(highway)for(size_t i=0;i<ends.size();++i){const float d=Dot(ends[i].direction,ends[(i+1)%ends.size()].direction);if(d>closest){closest=d;gore=i;}}

    // Far enough that neighbouring roads clear each other.
    float radius = widest * 1.1f;
    for (size_t i = 0; i < ends.size(); ++i) {
        const JunctionEnd& e0 = ends[i];
        const JunctionEnd& e1 = ends[(i + 1) % ends.size()];
        float gap = e1.angle - e0.angle;
        if (gap <= 0.0f) gap += 2.0f * kPi;
        gap = std::clamp(gap, Radians(20.0f), kPi);
        const auto width = [&](const JunctionEnd& end) {
            const Segment& s = *network.FindSegment(end.segment);
            return s.WidthAt(end.atStart ? 0.0f : 1.0f) * 0.5f + s.profile.sidewalkWidth;
        };
        const float w = std::max(width(e0), width(e1));
        radius = std::max(radius, w / std::tan(gap * 0.5f));
    }
    radius += 1.0f + node.junctionExtraWidth;
    if(highway) {
        radius=node.junctionLength;
        // Extend the two fork mouths until their complete sections clear.
        // Coincident initial tangents must not collapse to a street corner.
        const auto mouth=[&](const JunctionEnd& end,float distance){
            const auto* s=network.FindSegment(end.segment);const auto c=network.CurveOf(*s);
            const float limit=network.SegmentsAt(end.atStart ? s->b : s->a).size()>=3 ? .45f : .8f;
            float t=0;for(int k=1;k<=200;++k){t=limit*k/200;const auto p=c.At(end.atStart ? t : 1-t);if(Length(Horizontal(p-node.position))>=distance)break;}
            const float at=end.atStart ? t : 1-t;
            const Vec3 centre=c.At(at)+RightOf(HorizontalDirection(c.Tangent(at)))*s->ShiftAt(at);
            return std::make_pair(centre,s->WidthAt(at)*.5f+s->WalkAt(at));
        };
        for(;radius<300;radius+=2){const auto a=mouth(ends[gore],radius),b=mouth(ends[(gore+1)%ends.size()],radius);
            if(Length(Horizontal(a.first-b.first))>=a.second+b.second+.5f)break;
            if(radius>node.junctionLength*2)break;
        }
    }

    for (JunctionEnd& end : ends) {
        const Segment& s = *network.FindSegment(end.segment);
        const Curve curve = network.CurveOf(s);
        const float span = Length(Horizontal(curve.p3 - curve.p0));
        const float limit=highway&&network.SegmentsAt(end.atStart ? s.b : s.a).size()<3 ? .8f : .45f;
        const float r = std::min(radius, span * limit);
        // The parameter where the road is `r` from the node.
        float t = 0.0f;
        const int steps = 200;
        for (int k = 1; k <= steps; ++k) {
            const float tk = (float)k / steps;
            const Vec3 p = curve.At(end.atStart ? tk : 1.0f - tk);
            if (Length(Horizontal(p - node.position)) >= r) { t = tk; break; }
            t = tk;
        }
        end.trimT = end.atStart ? t : 1.0f - t;
    }
    return ends;
}

// Paint the nose at the inner edge of the auxiliary lane. Samples use the
// banked, shifted road deck. Markings never contribute collision triangles.
void MergeLanePaint(const Segment& road,bool end,bool forward,const std::vector<Station>& stations,
                    const MeshPiece& junction,bool w2c,MeshPiece& piece) {
    if (stations.size()<2) return;
    const float length=stations.back().distance;
    const float run=std::min(18.f,length*.8f);
    if (run<1.f) return;
    const int slot=forward ? road.MaxBackward()+road.Forward(end)-1 : road.MaxBackward()-road.Backward(end);
    const float side=forward ? 1.f : -1.f;
    auto point=[&](float fromMouth,float across) {
        const float d=end ? length-fromMouth : fromMouth;
        const auto hi=std::lower_bound(stations.begin()+1,stations.end(),d,
            [](const Station& st,float value){return st.distance<value;});
        const auto& lo=*(hi-1);
        auto at=[&](const Station& st){
            const float width=road.LaneSlotWidthAt(slot,st.t);
            const float edge=road.LaneCentreAt(slot,st.t)-side*width*.5f;
            return st.At(edge+side*across*width,.035f);
        };
        const float t=(d-lo.distance)/std::max(.0001f,hi->distance-lo.distance);
        Vec3 p=at(lo)*(1-t)+at(*hi)*t;
        // The nose lies on the intersection mesh. Its triangulation can have a
        // different height from the banked spline, especially on a grade.
        for (const auto& face : junction.areas) {
            if (face.surface!=kSurfaceRoad || face.outline.size()!=3) continue;
            const float high=std::max({face.outline[0].z,face.outline[1].z,face.outline[2].z})+1.f;
            const float hit=IntersectRayTriangle({{p.x,p.y,high},{0,0,-1}},face.outline[0],face.outline[1],face.outline[2]);
            if (hit>=0) { p.z=high-hit+.035f; break; }
        }
        return p;
    };
    auto& g=piece.Group(w2c ? "ARC_STUCCO_WHITE_01_D" : road.profile.sidewalkTexture);
    const Vec3 up{0,0,1};
    auto vertex=[&](float d,float x){return Vertex(point(d,x),up,.5f,.5f,0xffffffff);};
    const float step=std::min(2.2f,run/3);
    for(float d=0;d+step<=run+.001f;d+=step) {
        const float width=.32f*(1-d/run);
        AddQuad(g,vertex(d,0),vertex(d+step*.50f,width),vertex(d+step*.73f,width),vertex(d+step*.23f,0),up);
    }
}

// A gore ends at the first cross-section where both inner shoulders and walls
// fit. Record actual road vertices (including the editable ramp-mouth node).
struct GoreEdge {
    u32 road;
    size_t row;
    int side;
    float along;
    Vec3 edge, wall, back, up;
};

using StationMap = std::map<u32,std::vector<Station>>;

// Carry the texture phase across both ends of each joined ramp. The two
// materials can have different repeat lengths. Distribute a closed loop's
// fractional repeat over its circumference.
void RampTexturePhase(const Network& net,StationMap& sections,const std::set<std::pair<u32,u32>>& joins) {
    std::set<u32> visited;
    const auto follow=[&](u32 first,u32 start) {
        std::vector<std::pair<u32,bool>> chain;
        u32 id=first,from=start;Vec3 cycles{};
        while (visited.insert(id).second) {
            const auto& s=*net.FindSegment(id);
            const bool reverse=s.b==from;
            chain.emplace_back(id,reverse);
            const float span=sections.at(id).back().distance;
            cycles.x+=span/s.profile.textureLength;cycles.y+=span/s.profile.wallTextureLength;cycles.z+=span/8.f;
            from=reverse ? s.a : s.b;
            if (!joins.count({id,from})) break;
            const auto adjacent=net.SegmentsAt(from);
            id=adjacent[0]==id ? adjacent[1] : adjacent[0];
        }
        const auto loopRate=[&](float repeat){return from==start && repeat>.001f ? std::max(1.f,std::round(repeat))/repeat : 1.f;};
        Vec3 phase{};
        for (auto [segment,reverse]:chain) {
            auto& rows=sections.at(segment);
            const auto& p=net.FindSegment(segment)->profile;
            const float roadRate=loopRate(cycles.x)/p.textureLength,wallRate=loopRate(cycles.y)/p.wallTextureLength;
            const float deckRate=loopRate(cycles.z)/8.f;
            const float span=rows.back().distance;
            for (auto& row:rows) {
                const float d=reverse ? span-row.distance : row.distance;
                row.roadV=phase.x+d*roadRate;row.wallV=phase.y+d*wallRate;row.deckV=phase.z+d*deckRate;row.reverseUv=reverse;
            }
            phase.x+=span*roadRate;phase.y+=span*wallRate;phase.z+=span*deckRate;
        }
    };
    for (auto [id,node]:joins) if (!visited.count(id)) {
        const auto& road=*net.FindSegment(id);
        const auto other=road.a==node ? road.b : road.a;
        if (!joins.count({id,other})) follow(id,other);
    }
    for (auto [id,node]:joins) if (!visited.count(id)) follow(id,node);
}

std::vector<GoreEdge> TraceForkEdge(const Network& net,const StationMap& sections,const Segment& first,
                                    u32 hub,int outwardSide,Vec3 origin,Vec3 axis) {
    std::vector<GoreEdge> edge;
    std::set<u32> visited;
    const Segment* road=&first;
    u32 from=hub;
    while (road && visited.insert(road->id).second && sections.count(road->id)) {
        const bool reverse=road->b==from;
        const int side=reverse ? -outwardSide : outwardSide;
        const auto p=road->MeshProfile();
        const auto& rows=sections.at(road->id);
        for (size_t k=0;k<rows.size();++k) {
            const size_t i=reverse ? rows.size()-1-k : k;
            const auto& st=rows[i];
            auto at=[&](float offset,float height){return st.At(st.Across(offset,p.HalfRoad()),height);};
            const auto kerb=at(side*p.HalfRoad(),0);
            const float distance=Dot(kerb-origin,axis);
            if (!edge.empty() && (distance<edge.back().along-.01f || distance>150.f)) return edge;
            const auto wall=at(side*p.Edge(side),p.Walk(side) ? p.sidewalkHeight : 0.f);
            const auto back=wall+st.right*(side*(p.wallStyle==0 ? p.wallThickness : 0.f));
            edge.push_back({road->id,i,side,distance,kerb,wall,back,{0,0,p.wallHeight}});
        }
        from=reverse ? road->a : road->b;
        const auto next=net.SegmentsAt(from);
        if (next.size()!=2) break;
        road=net.FindSegment(next[0]==road->id ? next[1] : next[0]);
    }
    return edge;
}

void GoreTriangle(MeshPiece& piece,const std::array<Vec3,3>& triangle,Vec3 origin,Vec3 along,Vec3 across,
                  const std::string& white) {
    auto points=triangle;
    if (Cross(points[1]-points[0],points[2]-points[0]).z<0) std::swap(points[1],points[2]);
    if (Cross(points[1]-points[0],points[2]-points[0]).z<.00001f) return;
    const Vec3 up{0,0,1};
    piece.areas.push_back({{points[0],points[1],points[2]},kSurfaceRoad});
    // Inlay paint into the pavement. Both materials use the same split edges
    // on this triangle's plane, including after game mesh quantization.
    const auto emit=[&](const std::vector<Vec3>& polygon,bool stripe) {
        if (polygon.size()<3) return;
        auto& group=piece.Group(stripe ? white : "RDP_INTERSECTMIDTILE");
        const auto start=static_cast<u32>(group.vertices.size());
        for (const auto p:polygon)
            group.vertices.push_back(stripe ? Vertex(p,up,.5f,.5f,0xffffffff)
                : Vertex(p,up,p.x/kJunctionTile,p.y/kJunctionTile,Grey(.5f)));
        for (size_t j=1;j+1<polygon.size();++j)
            group.indices.insert(group.indices.end(),{start,start+u32(j),start+u32(j+1)});
    };
    std::vector<Vec3> remaining(points.begin(),points.end());
    if (white.empty()) {emit(remaining,false);return;}
    const auto phase=[&](Vec3 p){return Dot(p-origin,along)+.65f*Dot(p-origin,across);};
    const auto cut=[&](float boundary,bool stripe) {
        if (remaining.empty()) return;
        std::vector<Vec3> before,after;
        auto a=remaining.back();float da=phase(a)-boundary;
        for (const auto b:remaining) {
            const float db=phase(b)-boundary;
            if ((da<0 && db>0) || (da>0 && db<0)) {
                const auto cross=a+(b-a)*(da/(da-db));
                before.push_back(cross);after.push_back(cross);
            }
            if (db<=0) before.push_back(b);
            if (db>=0) after.push_back(b);
            a=b;da=db;
        }
        emit(before,stripe);remaining=std::move(after);
    };
    const float low=std::min({phase(points[0]),phase(points[1]),phase(points[2])});
    const float high=std::max({phase(points[0]),phase(points[1]),phase(points[2])});
    for (float stripe=std::floor(low/2.2f)*2.2f;stripe<high;stripe+=2.2f) {
        cut(stripe,false);cut(stripe+.55f,true);
    }
    emit(remaining,false);
}

void BuildForkGore(const Network& net,StationMap& sections,u32 hub,const Segment& main,
                   const Segment& ramp,bool w2c,std::vector<MeshPiece>& pieces) {
    if (!sections.count(main.id) || !sections.count(ramp.id) || main.profile.tunnelStyle || ramp.profile.tunnelStyle) return;
    const bool reverse=main.b==hub;
    const auto& trunk=sections.at(main.id);
    const auto& start=reverse ? trunk.back() : trunk.front();
    const auto& branch=sections.at(ramp.id);
    const auto& mouth=ramp.a==hub ? branch.front() : branch.back();
    const auto axis=start.forward*(reverse ? -1.f : 1.f);
    const int side=Dot(mouth.point-start.point,RightOf(axis))>=0 ? 1 : -1;
    const auto across=RightOf(axis)*float(side);
    const auto origin=start.point;
    std::vector<GoreEdge> edges[]={TraceForkEdge(net,sections,main,hub,side,origin,axis),
                                   TraceForkEdge(net,sections,ramp,hub,-side,origin,axis)};
    if (edges[0].size()<2 || edges[1].size()<2) return;
    // March both polylines outward in the same direction, stopping as soon as
    // the backs of both barriers clear. Each wall restarts on an existing row.
    size_t last[2]={0,0};
    for (;;) {
        const auto& a=edges[0][last[0]];const auto& b=edges[1][last[1]];
        if (last[0] && last[1] && Dot(b.back-a.back,across)>=.35f && Dot(b.edge-a.edge,across)>=3.f) break;
        if (last[0]+1>=edges[0].size() || last[1]+1>=edges[1].size()) return;
        const int advance=edges[0][last[0]+1].along<edges[1][last[1]+1].along ? 0 : 1;
        ++last[advance];
    }
    MeshPiece piece;piece.segment=ramp.id;
    piece.name="ROAD_NOSE_"+std::to_string(hub)+"_"+std::to_string(ramp.id);
    const auto white=w2c ? "ARC_STUCCO_WHITE_01_D" : main.profile.sidewalkTexture;
    size_t pos[2]={0,0};
    while (pos[0]<last[0] || pos[1]<last[1]) {
        const int k=pos[1]==last[1] || (pos[0]<last[0] && edges[0][pos[0]+1].along<edges[1][pos[1]+1].along) ? 0 : 1;
        const auto& a=edges[k][pos[k]];const auto& b=edges[k][++pos[k]];
        if (a.road!=b.road) continue;
        sections.at(a.road)[std::min(a.row,b.row)].openSides |= a.side<0 ? 1 : 2;
        const auto c=edges[1-k][pos[1-k]].edge;
        // Overlapping decks need no infill. Clip at their actual crossing.
        const auto delta=b.edge-a.edge;
        const float signedArea=Cross(delta,c-a.edge).z * (k==0 ? -side : side);
        if (signedArea>.00001f) GoreTriangle(piece,{a.edge,b.edge,c},origin,axis,across,white);
    }
    const auto& a=edges[0][last[0]];const auto& b=edges[1][last[1]];
    const auto& pa=net.FindSegment(a.road)->profile;const auto& pb=net.FindSegment(b.road)->profile;
    // Cover the short skewed join behind the nose: the two sidewalks begin on
    // distinct section planes, particularly on a curved or banked ramp.
    Vec3 tail[2];
    for (int k:{0,1}) {
        auto j=last[k];
        while (j+1<edges[k].size() && edges[k][j].along<edges[k][last[k]].along+2.f) ++j;
        tail[k]=edges[k][j].edge-Vec3{0,0,.025f};
    }
    GoreTriangle(piece,{a.edge,tail[0],b.edge},origin,axis,across,{});
    GoreTriangle(piece,{tail[0],tail[1],b.edge},origin,axis,across,{});
    // Return the two solid walls into one bevelled nose, wholly inside the gore.
    if (pa.Wall(a.side) && pb.Wall(b.side) && pa.wallStyle==0 && pb.wallStyle==0 &&
        pa.wallHeight>.01f && pb.wallHeight>.01f) {
        const float setback=std::min({1.4f,std::max(0.f,a.along)*.18f,std::max(0.f,b.along)*.18f});
        auto tip=(a.wall+b.wall)*.5f-axis*(setback+.5f*std::fabs(Dot(a.wall-b.wall,axis)));
        for (const auto& area:piece.areas) {
            const auto& v=area.outline;
            const float high=std::max({v[0].z,v[1].z,v[2].z})+1.f;
            const float hit=IntersectRayTriangle({{tip.x,tip.y,high},{0,0,-1}},v[0],v[1],v[2]);
            if (hit>=0) {tip.z=high-hit;break;}
        }
        const auto rise=(a.up+b.up)*.5f;
        for (int k:{0,1}) {
            const auto& end=k ? b : a;const auto& p=k ? pb : pa;
            const auto front=HorizontalDirection(Cross(tip-end.wall,{0,0,1}));
            auto& group=piece.Group(p.wallTexture);
            auto panel=[&](Vec3 u,Vec3 v,Vec3 w,Vec3 x,Vec3 normal) {
                const auto begin=group.indices.size();
                AddQuad(group,Vertex(u,normal,0,0,Grey(.5f)),Vertex(v,normal,1,0,Grey(.5f)),
                        Vertex(w,normal,1,1,Grey(.5f)),Vertex(x,normal,0,1,Grey(.5f)),normal,p.wallQuarterTurns);
                for(size_t j=begin;j<group.indices.size();j+=3)
                    piece.overhead.push_back({group.vertices[group.indices[j]].position,group.vertices[group.indices[j+1]].position,group.vertices[group.indices[j+2]].position});
            };
            panel(end.wall,end.wall+end.up,tip+rise,tip,Dot(front,axis)>0 ? front*-1.f : front);
            panel(end.wall+end.up,end.back+end.up,tip+rise,tip+rise,{0,0,1});
            panel(end.wall,tip,end.back,end.back,{0,0,-1});
            if (!k) {
                panel(a.back+a.up,b.back+b.up,tip+rise,tip+rise,{0,0,1});
                panel(a.back,b.back,b.back+b.up,a.back+a.up,axis);
                panel(a.back,tip,b.back,b.back,{0,0,-1});
            }
            if (p.wallThickness<=0) piece.walls.push_back({{end.wall,tip},true,0,kSurfaceWall});
        }
    }
    if(piece.VertexCount()) pieces.push_back(std::move(piece));
}

// A fork has a concave gore. A fan from its node crosses that opening; clip
// ears instead and use these exact triangles for the visible and collision mesh.
std::vector<std::array<u32,3>> TriangulateOutline(const std::vector<Vec3>& p,bool preserveBoundary=false) {
    std::vector<u32> ring;std::vector<std::array<u32,3>> out;
    const auto cross=[&](u32 a,u32 b,u32 c){return double(p[b].x-p[a].x)*(p[c].y-p[a].y)-double(p[b].y-p[a].y)*(p[c].x-p[a].x);};
    for(u32 i=0;i<p.size();++i)if(ring.empty()||Length(Horizontal(p[i]-p[ring.back()]))>.0001f)ring.push_back(i);
    if(ring.size()>2&&Length(Horizontal(p[ring.front()]-p[ring.back()]))<.0001f)ring.pop_back();
    double area=0;for(size_t i=0;i<ring.size();++i){const auto& a=p[ring[i]];const auto& b=p[ring[(i+1)%ring.size()]];area+=double(a.x)*b.y-double(a.y)*b.x;}
    // Ear clipping assumes a simple contour. A folded approach can put
    // two corners on top of each other even after sorting the mouths.
    for (size_t i = 0; i < ring.size(); ++i) {
        const u32 a = ring[i], b = ring[(i + 1) % ring.size()];
        for (size_t j = i + 2; j < ring.size(); ++j) {
            const u32 c = ring[j], d = ring[(j + 1) % ring.size()];
            if (a == d) continue;
            const double abc = cross(a,b,c), abd = cross(a,b,d);
            const double cda = cross(c,d,a), cdb = cross(c,d,b);
            if (abc * abd < 0 && cda * cdb < 0) return {};
        }
    }
    if(area<0)std::reverse(ring.begin(),ring.end());
    while(ring.size()>3) {
        bool clipped=false;
        for(size_t i=0;i<ring.size();++i) {
            const u32 a=ring[(i+ring.size()-1)%ring.size()],b=ring[i],c=ring[(i+1)%ring.size()];
            const double turn=cross(a,b,c);
            if(std::abs(turn)<1e-7){if(preserveBoundary)continue;ring.erase(ring.begin()+i);clipped=true;break;}
            if(turn<0)continue;
            bool inside=false;for(auto v:ring)if(v!=a&&v!=b&&v!=c&&cross(a,b,v)>=-1e-7&&cross(b,c,v)>=-1e-7&&cross(c,a,v)>=-1e-7){inside=true;break;}
            if(inside)continue;
            out.push_back({a,b,c});ring.erase(ring.begin()+i);clipped=true;break;
        }
        if(!clipped)return {};
    }
    if(ring.size()==3&&cross(ring[0],ring[1],ring[2])>1e-7)out.push_back({ring[0],ring[1],ring[2]});
    return out;
}

// Render and collide against the very same triangles, also at concave mouths.
bool FillJunctionSurface(MeshPiece& piece, const std::vector<Vec3>& outline) {
    const auto triangles = TriangulateOutline(outline);
    if (triangles.empty()) return false;
    const Vec3 up{0, 0, 1};
    auto& surface = piece.Group("RDP_INTERSECTMIDTILE");
    const auto base = static_cast<u32>(surface.vertices.size());
    for (const Vec3& p : outline)
        surface.vertices.push_back(Vertex(p, up, p.x / kJunctionTile, p.y / kJunctionTile, Grey(.5f)));
    for (const auto& triangle : triangles) {
        CollisionArea area;
        area.surface = kSurfaceRoad;
        for (u32 i : triangle) {
            surface.indices.push_back(base + i);
            area.outline.push_back(outline[i]);
        }
        piece.areas.push_back(std::move(area));
    }
    return true;
}

// Boundary of overlapping road ribbons. Split at every intersection, retain
// only exterior sub-edges, then follow the connected outer loop. Z stays on
// the original section boundary; no centreline or road width is moved.
std::vector<Vec3> RibbonUnion(const std::vector<std::vector<Vec3>>& polygons) {
    const auto cross=[](Vec3 a,Vec3 b){return double(a.x)*b.y-double(a.y)*b.x;};
    const auto inside=[&](Vec3 p,const std::vector<Vec3>& polygon){
        bool in=false;for(size_t i=0,j=polygon.size()-1;i<polygon.size();j=i++) {
            const auto a=polygon[i],b=polygon[j];
            if((a.y>p.y)!=(b.y>p.y)&&p.x<(b.x-a.x)*(p.y-a.y)/(b.y-a.y)+a.x)in=!in;
        }return in;
    };
    struct Edge{Vec3 a,b;bool used=false;};std::vector<Edge> edges;
    for(size_t n=0;n<polygons.size();++n)for(size_t i=0;i<polygons[n].size();++i) {
        const auto a=polygons[n][i],b=polygons[n][(i+1)%polygons[n].size()],d=b-a;
        if(Length(Horizontal(d))<.0001f)continue;
        std::vector<double> cuts{0,1};
        for(size_t m=0;m<polygons.size();++m)if(m!=n)for(size_t j=0;j<polygons[m].size();++j) {
            const auto c=polygons[m][j],e=polygons[m][(j+1)%polygons[m].size()]-c;
            const auto det=cross(d,e);
            if(std::abs(det)>1e-9){const double t=cross(c-a,e)/det,u=cross(c-a,d)/det;if(t>1e-7&&t<1-1e-7&&u>=-1e-7&&u<=1+1e-7)cuts.push_back(t);}
            else if(std::abs(cross(c-a,d))<1e-5){const double length=Dot(Horizontal(d),Horizontal(d));for(auto p:{c,c+e}){const double t=Dot(Horizontal(p-a),Horizontal(d))/length;if(t>0&&t<1)cuts.push_back(t);}}
        }
        std::sort(cuts.begin(),cuts.end());
        for(size_t k=1;k<cuts.size();++k) {
            if(cuts[k]-cuts[k-1]<1e-6)continue;
            const Vec3 p=a+d*float(cuts[k-1]),q=a+d*float(cuts[k]),mid=(p+q)*.5f;
            // A point just outside this CCW polygon must also be outside the
            // other ribbons, including coincident/collinear shared boundaries.
            const Vec3 test=mid+RightOf(HorizontalDirection(d))*.001f;
            bool covered=false;for(size_t m=0;m<polygons.size();++m)if(m!=n&&inside(test,polygons[m])){covered=true;break;}
            if(covered)continue;
            bool duplicate=false;for(const auto& e:edges)if(Length(Horizontal(e.a-p))<.002f&&Length(Horizontal(e.b-q))<.002f){duplicate=true;break;}
            if(!duplicate)edges.push_back({p,q});
        }
    }
    std::vector<Vec3> best;double largest=0;
    for(size_t seed=0;seed<edges.size();++seed)if(!edges[seed].used) {
        std::vector<Vec3> loop;size_t index=seed;
        for(size_t guard=0;guard<=edges.size();++guard) {
            auto& e=edges[index];if(e.used)break;e.used=true;loop.push_back(e.a);
            if(Length(Horizontal(e.b-loop.front()))<.005f)break;
            size_t next=edges.size();float distance=.005f;
            for(size_t j=0;j<edges.size();++j)if(!edges[j].used){const float d=Length(Horizontal(edges[j].a-e.b));if(d<distance){distance=d;next=j;}}
            if(next==edges.size()){loop.clear();break;}index=next;
        }
        double area=0;for(size_t i=0;i<loop.size();++i)area+=cross(loop[i],loop[(i+1)%loop.size()]);
        if(area>largest){largest=area;best=std::move(loop);}
    }
    return best;
}

} // namespace

// ---------------------------------------------------------------------------

Vec3 Curve::At(float t) const {
    const float s = 1.0f - t;
    return p0 * (s * s * s) + p1 * (3.0f * s * s * t) + p2 * (3.0f * s * t * t) + p3 * (t * t * t);
}

Vec3 Curve::Second(float t) const {
    return (p2 - p1 * 2.0f + p0) * (6.0f * (1.0f - t)) + (p3 - p2 * 2.0f + p1) * (6.0f * t);
}

Vec3 Curve::Tangent(float t) const {
    const float s = 1.0f - t;
    return (p1 - p0) * (3.0f * s * s) + (p2 - p1) * (6.0f * s * t) + (p3 - p2) * (3.0f * t * t);
}

MeshGroup& MeshPiece::Group(const std::string& texture) {
    for (MeshGroup& g : groups)
        if (g.texture == texture) return g;
    groups.push_back({});
    groups.back().texture = texture;
    return groups.back();
}

bool PickRoadSurface(const std::vector<MeshPiece>& pieces,const Ray& ray,float& distance) {
    bool found=false;
    for(const auto& piece:pieces) {
        const auto bounds=piece.Bounds();if(!bounds.Valid()||IntersectRayAabb(ray,bounds)<0)continue;
        for(const auto& group:piece.groups)for(size_t i=0;i+2<group.indices.size();i+=3) {
            const auto a=group.vertices[group.indices[i]].position,b=group.vertices[group.indices[i+1]].position,c=group.vertices[group.indices[i+2]].position;
            const auto normal=Cross(b-a,c-a);if(normal.z<Length(normal)*.01f)continue;
            const float hit=IntersectRayTriangle(ray,a,b,c);
            if(hit>=0&&hit<distance){distance=hit;found=true;}
        }
    }return found;
}

size_t MeshPiece::VertexCount() const {
    size_t n = 0;
    for (const MeshGroup& g : groups) n += g.vertices.size();
    return n;
}

Aabb MeshPiece::Bounds() const {
    Aabb box;
    for (const MeshGroup& g : groups)
        for (const MeshVertex& v : g.vertices) box.Add(v.position);
    for(const auto& wall:walls)for(const auto& p:wall.points){box.Add(p);box.Add(p+Vec3{0,0,wall.height});}
    for(const auto& strip:strips){for(const auto& p:strip.left)box.Add(p);for(const auto& p:strip.right)box.Add(p);}
    return box;
}

// ---------------------------------------------------------------------------

const Node* Network::FindNode(u32 id) const {
    const int i = NodeIndex(id);
    return i < 0 ? nullptr : &nodes_[(size_t)i];
}
Node* Network::FindNode(u32 id) {
    const int i = NodeIndex(id);
    return i < 0 ? nullptr : &nodes_[(size_t)i];
}
const Segment* Network::FindSegment(u32 id) const {
    const int i = SegmentIndex(id);
    return i < 0 ? nullptr : &segments_[(size_t)i];
}
Segment* Network::FindSegment(u32 id) {
    const int i = SegmentIndex(id);
    return i < 0 ? nullptr : &segments_[(size_t)i];
}
int Network::NodeIndex(u32 id) const {
    for (size_t i = 0; i < nodes_.size(); ++i)
        if (nodes_[i].id == id) return (int)i;
    return -1;
}
int Network::SegmentIndex(u32 id) const {
    for (size_t i = 0; i < segments_.size(); ++i)
        if (segments_[i].id == id) return (int)i;
    return -1;
}

u32 Network::AddNode(const Vec3& position) {
    Node node;
    node.id = nextId_++;
    node.position = position;
    nodes_.push_back(node);
    SetDirty();
    return node.id;
}

Segment* Network::AddSegment(u32 a, u32 b, const RoadProfile& profile) {
    if (a == b || !FindNode(a) || !FindNode(b)) return nullptr;
    for (const Segment& s : segments_)
        if ((s.a == a && s.b == b) || (s.a == b && s.b == a)) return nullptr;
    Segment segment;
    segment.id = nextId_++;
    segment.a = a;
    segment.b = b;
    segment.profile = profile;
    segment.profile.SetWallStyle(profile.wallStyle);
    if(SegmentsAt(a).size()<2){segment.widthA=FindNode(a)->roadWidth;segment.medianA=FindNode(a)->medianWidth;segment.walkA=FindNode(a)->walkWidth;segment.heightA=FindNode(a)->tunnelHeight;}
    if(SegmentsAt(b).size()<2){segment.widthB=FindNode(b)->roadWidth;segment.medianB=FindNode(b)->medianWidth;segment.walkB=FindNode(b)->walkWidth;segment.heightB=FindNode(b)->tunnelHeight;}
    segments_.push_back(segment);
    for(bool end:{false,true}) {
        if(SegmentsAt(end ? b : a).size()>2)continue;
        const auto* n=FindNode(end ? b : a);if(!n->lanesForward&&!n->lanesBackward)continue;
        const auto direction=FindNode(b)->position-FindNode(a)->position;
        const float yaw=Radians(n->hasHeading ? n->heading : n->laneHeading);
        const bool same=Dot(direction,Vec3{std::cos(yaw),std::sin(yaw),0})>=0;
        auto& road=segments_.back();
        (end ? road.forwardB : road.forwardA)=same ? n->lanesForward : n->lanesBackward;
        (end ? road.backwardB : road.backwardA)=same ? n->lanesBackward : n->lanesForward;
    }
    SetDirty();
    return &segments_.back();
}

std::vector<u32> Network::SegmentsAt(u32 node) const {
    std::vector<u32> out;
    for (const Segment& s : segments_)
        if (s.a == node || s.b == node) out.push_back(s.id);
    return out;
}

void Network::RemoveNode(u32 id) {
    dirtAreas_.erase(std::remove_if(dirtAreas_.begin(),dirtAreas_.end(),[&](const DirtArea& area){
        return std::any_of(area.sides.begin(),area.sides.end(),[&](const DirtSide& side){
            const auto* road=FindSegment(side.road);return road && (road->a==id || road->b==id);
        });
    }),dirtAreas_.end());
    collisionLines_.erase(std::remove_if(collisionLines_.begin(),collisionLines_.end(),[&](const auto& line){
        const auto* s=FindSegment(line.road);return s&&(s->a==id||s->b==id);
    }),collisionLines_.end());
    std::vector<u32> ends;
    for (const Segment& s : segments_)
        if (s.a == id || s.b == id) ends.push_back(s.a == id ? s.b : s.a);
    segments_.erase(std::remove_if(segments_.begin(), segments_.end(),
                                   [&](const Segment& s) { return s.a == id || s.b == id; }),
                    segments_.end());
    nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(), [&](const Node& n) { return n.id == id; }),
                 nodes_.end());
    cuts_.erase(std::remove_if(cuts_.begin(), cuts_.end(), [&](const GameCut& c) { return c.node == id; }),
                cuts_.end());
    gameJunctions_.erase(std::remove_if(gameJunctions_.begin(), gameJunctions_.end(),
                                        [&](const GameJunction& j) { return j.node == id; }),
                         gameJunctions_.end());
    for (u32 end : ends)
        if (SegmentsAt(end).empty())
            nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(), [&](const Node& n) { return n.id == end; }),
                         nodes_.end());
    SetDirty();
}

bool Network::EndDirection(u32 node, Vec3& into, const Segment*& segment) const {
    for (u32 id : SegmentsAt(node)) {
        const Segment* s = FindSegment(id);
        if (!s) continue;
        const Curve c = CurveOf(*s);
        const Vec3 t = s->a == node ? c.Tangent(0.0f) * -1.0f : c.Tangent(1.0f);
        into = HorizontalDirection(t);
        segment = s;
        return true;
    }
    return false;
}

bool Network::BuildFaceJunctionPiece(const FaceJunction& j, MeshPiece& piece) const {
    const Node* n = FindNode(j.node);
    Vec3 into;
    const Segment* s = nullptr;
    if (!n || !EndDirection(j.node, into, s)) return false;
    char name[64];
    std::snprintf(name, sizeof(name), "ROAD_F%u", j.node);
    piece.name = name;
    piece.node = j.node;
    BuildFaceJunction(j, n->position, into, s->profile, piece);
    return true;
}

std::vector<GameCut> Network::Cuts() const {
    std::vector<GameCut> out = cuts_;
    for (const FaceJunction& j : faceJunctions_) {
        if (!FindNode(j.node)) continue;
        for (GameCut& c : j.Cuts()) out.push_back(std::move(c));
    }
    for (const GameJunction& j : gameJunctions_) {
        float mouthHalf = 0.0f, branchWalk = 0.0f;
        MouthOf(j, mouthHalf, branchWalk);
        out.push_back(j.Cut(j.HalfLength(mouthHalf, branchWalk)));
    }
    return out;
}

void Network::MouthOf(const GameJunction& j, float& half, float& walk) const {
    half = 4.0f;
    walk = j.walkNear;
    for (u32 id : SegmentsAt(j.node)) {
        const Segment* s = FindSegment(id);
        if (!s || s->routeOnly) continue;
        half = s->WidthAt(s->a == j.node ? 0.0f : 1.0f) * 0.5f;
        walk = s->profile.sidewalkWidth > 0.01f ? s->profile.sidewalkWidth : 0.0f;
        break;
    }
}

bool Network::UpdateFollowers() {
    bool moved = false;
    // A new road leaving one of the game's roads starts at the junction's
    // mouth, square to the road.
    for (const GameJunction& j : gameJunctions_) {
        Node* node = FindNode(j.node);
        if (!node) continue;
        const Vec3 out = j.Out();
        const Vec3 at = j.At(0.0f, j.halfRoad + j.walkNear, 1.0f);
        const float heading = Degrees(std::atan2(out.y, out.x));
        if (Length(at - node->position) > 1e-4f || !node->hasHeading || std::fabs(node->heading - heading) > 1e-3f)
            moved = true;
        node->position = at;
        node->hasHeading = true;
        node->heading = heading;
    }
    for (Node& node : nodes_) {
        if (!node.follow) continue;
        const Node* leader = FindNode(node.follow);
        if (!leader) { node.follow = 0; continue; }
        const float h = Radians(leader->heading);
        const Vec3 right{ std::sin(h), -std::cos(h), 0.0f };
        const Vec3 at = leader->position + right * node.followOffset;
        if (Length(at - node.position) > 1e-4f || !node.hasHeading || node.heading != leader->heading) moved = true;
        node.position = at;
        node.hasHeading = true;
        node.heading = leader->heading;
    }
    if (moved) SetDirty();
    return moved;
}

std::set<u32> Network::GroupNodes(const std::set<u32>& roads) const {
    std::set<u32> ids;
    for (auto id:roads) if (const auto* road=FindSegment(id)) {
        ids.insert(road->a); ids.insert(road->b);
    }
    return ids;
}

Vec3 Network::GroupCentre(const std::set<u32>& roads) const {
    const auto nodes=GroupNodes(roads);
    Vec3 sum{};
    for (auto id:nodes) sum=sum+FindNode(id)->position;
    return nodes.empty() ? sum : sum*(1.f/float(nodes.size()));
}

void Network::TransformGroup(const std::set<u32>& roads,Vec3 shift,float degrees) {
    const auto nodes=GroupNodes(roads);
    if (nodes.empty()) return;
    const auto pivot=GroupCentre(roads);
    const float cs=std::cos(Radians(degrees)),sn=std::sin(Radians(degrees));
    const auto rotate=[&](Vec3 v){return Vec3{cs*v.x-sn*v.y,sn*v.x+cs*v.y,v.z};};
    const auto angle=[&](float a){return std::remainder(a+degrees,360.f);};
    for(auto id:nodes) {
        auto& n=*FindNode(id);
        n.position=pivot+rotate(n.position-pivot)+shift;
        n.heading=angle(n.heading); n.laneHeading=angle(n.laneHeading); n.bankHeading=angle(n.bankHeading);
    }
    for(auto id:roads) if(auto* s=FindSegment(id)) {
        if(s->directionA)s->directionA=angle(*s->directionA);
        if(s->directionB)s->directionB=angle(*s->directionB);
        for(auto& anchor:s->branchAnchor)anchor=rotate(anchor);
    }
    for(auto& area:dirtAreas_) for(size_t i=0;i<area.sides.size();++i) {
        auto& side=area.sides[i];
        if(roads.count(side.road)&&roads.count(area.sides[(i+1)%area.sides.size()].road)) {
            side.bend=rotate(side.bend);
            for(auto& knot:side.knots)knot.offset=rotate(knot.offset);
        }
    }
    UpdateFollowers();
    SetDirty();
}

std::set<u32> Network::DuplicateGroup(const std::set<u32>& roads,Vec3 shift) {
    std::map<u32,u32> nodes,segments;
    for(auto id:GroupNodes(roads)) {
        Node n=*FindNode(id);
        n.id=nextId_++; n.position=n.position+shift;
        nodes[id]=n.id; nodes_.push_back(n);
    }
    for(const auto& pair:nodes) {
        auto& n=*FindNode(pair.second);
        n.follow=nodes.count(n.follow) ? nodes.at(n.follow) : 0;
    }
    for(auto id:roads) if(const auto* source=FindSegment(id)) {
        Segment s=*source;
        // Automatic tangents at a copied boundary no longer have their neighbouring roads.
        const auto curve=CurveOf(s);
        for(int end=0;end<2;++end) {
            const auto at=SegmentsAt(end?s.b:s.a);
            if(std::all_of(at.begin(),at.end(),[&](u32 n){return roads.count(n);}))continue;
            const Vec3 v=end ? curve.p2-curve.p3 : curve.p1-curve.p0;
            (end?s.directionB:s.directionA)=Degrees(std::atan2(v.y,v.x));
            (end?s.handleB:s.handleA)=std::hypot(v.x,v.y);
            (end?s.liftSetB:s.liftSetA)=true;
            (end?s.liftB:s.liftA)=v.z;
        }
        s.a=nodes.at(s.a); s.b=nodes.at(s.b); s.id=nextId_++;
        segments[id]=s.id; segments_.push_back(s);
    }
    const size_t areas=dirtAreas_.size(),lines=collisionLines_.size();
    for(size_t i=0;i<areas;++i) {
        auto area=dirtAreas_[i];
        if(!std::all_of(area.sides.begin(),area.sides.end(),[&](const auto& side){return segments.count(side.road);})) continue;
        for(auto& side:area.sides)side.road=segments.at(side.road);
        area.id=nextId_++; dirtAreas_.push_back(std::move(area));
    }
    for(size_t i=0;i<lines;++i) {
        auto line=collisionLines_[i];
        if(!segments.count(line.road))continue;
        line.id=nextId_++; line.road=segments.at(line.road); line.shifts.clear();
        collisionLines_.push_back(std::move(line));
    }
    std::set<u32> result;
    for(const auto& pair:segments)result.insert(pair.second);
    if(!result.empty())SetDirty();
    return result;
}

void Network::RemoveSegment(u32 id) {
    dirtAreas_.erase(std::remove_if(dirtAreas_.begin(),dirtAreas_.end(),[&](const DirtArea& area){
        return std::any_of(area.sides.begin(),area.sides.end(),[&](const DirtSide& side){return side.road==id;});
    }),dirtAreas_.end());
    const Segment* segment = FindSegment(id);
    if (!segment) return;
    collisionLines_.erase(std::remove_if(collisionLines_.begin(),collisionLines_.end(),[=](const auto& line){return line.road==id;}),collisionLines_.end());
    const u32 a = segment->a, b = segment->b;
    segments_.erase(segments_.begin() + SegmentIndex(id));
    for (u32 end : { a, b }) {
        if (!SegmentsAt(end).empty()) continue;
        const auto removeAttachments=[end](auto& entries) {
            entries.erase(std::remove_if(entries.begin(),entries.end(),[end](const auto& entry){return entry.node==end;}),entries.end());
        };
        removeAttachments(cuts_); removeAttachments(gameJunctions_); removeAttachments(faceJunctions_);
        for (auto& node:nodes_) if (node.follow==end) node.follow=0;
        nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(), [end](const Node& n){return n.id==end;}),nodes_.end());
    }
    SetDirty();
}

void Network::MergeNodes(u32 from, u32 into) {
    if (from == into || !FindNode(from) || !FindNode(into)) return;
    if (FindNode(from)->expansionJoint) FindNode(into)->expansionJoint = true;
    for (Segment& s : segments_) {
        if (s.a == from) s.a = into;
        if (s.b == from) s.b = into;
    }
    for (GameCut& c : cuts_)
        if (c.node == from) c.node = into;
    for (GameJunction& j : gameJunctions_)
        if (j.node == from) j.node = into;
    // Loops, and second segments between the same two nodes, go.
    std::vector<Segment> kept;
    for (const Segment& s : segments_) {
        if (s.a == s.b) continue;
        const bool twin = std::any_of(kept.begin(), kept.end(), [&](const Segment& k) {
            return (k.a == s.a && k.b == s.b) || (k.a == s.b && k.b == s.a);
        });
        if (!twin) kept.push_back(s);
    }
    segments_ = std::move(kept);
    nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(), [&](const Node& n) { return n.id == from; }),
                 nodes_.end());
    SetDirty();
}

u32 Network::SplitSegment(u32 segmentId, float t) {
    const Segment* segment = FindSegment(segmentId);
    if (!segment || t <= 0.00001f || t >= 0.99999f) return 0;
    const Segment copy = *segment;
    const Curve curve = CurveOf(copy);
    const auto lerp = [t](Vec3 a, Vec3 b) { return a + (b - a) * t; };
    const auto a = lerp(curve.p0, curve.p1), b = lerp(curve.p1, curve.p2), c = lerp(curve.p2, curve.p3);
    const auto d = lerp(a, b), e = lerp(b, c);
    const Vec3 point = lerp(d, e);
    const Vec3 direction = HorizontalDirection(curve.Tangent(t));
    const bool splitBank=FindNode(copy.a)->bank.has_value() || FindNode(copy.b)->bank.has_value();
    const float middleBank=splitBank ? BankAt(copy,t) : 0.f;
    const auto middleMedian=copy.MedianAt(t);
    const auto middleWalk=copy.WalkAt(t),middleHeight=copy.HeightAt(t);

    segments_.erase(segments_.begin() + SegmentIndex(segmentId));
    const u32 middle = AddNode(point);
    Node* node = FindNode(middle);
    // The new node keeps the curve's direction, so the road does not bend.
    node->hasHeading = true;
    node->heading = Degrees(std::atan2(direction.y, direction.x));
    if (splitBank) { node->bank=middleBank; node->bankHeading=node->heading; }
    if(copy.medianA || copy.medianB)node->medianWidth=middleMedian;
    if(copy.walkA || copy.walkB)node->walkWidth=middleWalk;
    if(copy.heightA || copy.heightB)node->tunnelHeight=middleHeight;
    std::optional<float> middleWidth;
    if (copy.widthA || copy.widthB) middleWidth = copy.WidthAt(t);
    node->roadWidth=middleWidth;
    const auto preserve = [&](Segment* piece, Vec3 start, Vec3 end,
                              std::optional<float> startWidth, std::optional<float> endWidth) {
        if (!piece) return;
        piece->handleA = Length(Horizontal(start));
        piece->handleB = Length(Horizontal(end));
        piece->directionA = Degrees(std::atan2(start.y, start.x));
        piece->directionB = Degrees(std::atan2(end.y, end.x));
        piece->liftA = start.z;
        piece->liftB = end.z;
        piece->liftSetA = piece->liftSetB = true;
        piece->shift = piece->a == copy.a ? copy.shift : copy.ShiftAt(t);
        if (copy.shiftB) piece->shiftB = piece->b == copy.b ? *copy.shiftB : copy.ShiftAt(t);
        if (piece->a == copy.a) piece->branchArms[0] = copy.branchArms[0];
        if (piece->b == copy.b) piece->branchArms[1] = copy.branchArms[1];
        if (piece->a == copy.a) piece->branchAnchor[0] = copy.branchAnchor[0];
        if (piece->b == copy.b) piece->branchAnchor[1] = copy.branchAnchor[1];
        piece->widthA = startWidth;
        piece->widthB = endWidth;
        piece->raceTraffic = copy.raceTraffic;
        piece->routeOnly = copy.routeOnly;
        piece->medianA=piece->a==copy.a ? copy.medianA : node->medianWidth;
        piece->medianB=piece->b==copy.b ? copy.medianB : node->medianWidth;
        piece->walkA=piece->a==copy.a ? copy.walkA : node->walkWidth;
        piece->walkB=piece->b==copy.b ? copy.walkB : node->walkWidth;
        piece->heightA=piece->a==copy.a ? copy.heightA : node->tunnelHeight;
        piece->heightB=piece->b==copy.b ? copy.heightB : node->tunnelHeight;
    };
    const auto left=AddSegment(copy.a,middle,copy.profile)->id;
    const auto right=AddSegment(middle,copy.b,copy.profile)->id;
    preserve(FindSegment(left), a - curve.p0, d - point, copy.widthA, middleWidth);
    preserve(FindSegment(right), e - point, c - curve.p3, middleWidth, copy.widthB);
    auto* first=FindSegment(left);
    auto* second=FindSegment(right);
    if(copy.profile.guideSign) {
        const bool onLeft=copy.profile.guideFraction<=t;
        first->profile.guideSign=onLeft;
        second->profile.guideSign=!onLeft;
        if(onLeft)first->profile.guideFraction=copy.profile.guideFraction/t;
        else second->profile.guideFraction=(copy.profile.guideFraction-t)/(1.f-t);
    }
    first->laneTurns[0]=copy.laneTurns[0];
    second->laneTurns[1]=copy.laneTurns[1];
    first->forwardA=copy.forwardA; first->backwardA=copy.backwardA;
    second->forwardB=copy.forwardB; second->backwardB=copy.backwardB;
    if(copy.forwardA || copy.forwardB || copy.backwardA || copy.backwardB) {
        const float weight=Segment::Blend(t);
        first->forwardB=second->forwardA=int(std::lround(copy.Forward(false)*(1-weight)+copy.Forward(true)*weight));
        first->backwardB=second->backwardA=int(std::lround(copy.Backward(false)*(1-weight)+copy.Backward(true)*weight));
    }
    for (auto& area:dirtAreas_) {
        std::vector<DirtSide> remapped;
        for (const auto& side:area.sides) {
            if (side.road!=segmentId) {remapped.push_back(side);continue;}
            const auto append=[&](float a,float b,bool last) {
                const bool lower=a<=t && b<=t;
                const float base=lower ? 0.f : t, span=lower ? t : 1.f-t;
                auto part=side;
                part.road=lower ? left : right;part.from=(a-base)/span;part.to=(b-base)/span;
                if (!last) {part.bend={};part.knots.clear();part.linkWall=false;}
                remapped.push_back(std::move(part));
            };
            if ((side.from-t)*(side.to-t)<0) {append(side.from,t,false);append(t,side.to,true);}
            else append(side.from,side.to,true);
        }
        area.sides=std::move(remapped);
    }
    std::vector<CollisionLine> extra;
    for(auto& line:collisionLines_)if(line.road==segmentId) {
        auto second=line;line.road=left;second.road=right;
        // The UI resolves the joins afresh against real wall faces after splitting.
        line.shifts.clear();second.shifts.clear();extra.push_back(std::move(second));
    }
    for(auto& line:extra)AddCollisionLine(std::move(line));
    SetDirty();
    return middle;
}

int Network::TurnTo(u32 node,const Segment& incoming,const Segment& exit) const {
    const bool end=incoming.b==node,atB=exit.b==node;
    if(incoming.id==exit.id || exit.routeOnly || !(atB ? exit.Backward(true) : exit.Forward(false)))return 0;
    const Vec3 forward=HorizontalDirection(CurveOf(incoming).Tangent(end ? 1.f : 0.f))*(end ? 1.f : -1.f);
    const Vec3 out=HorizontalDirection(CurveOf(exit).Tangent(atB ? 1.f : 0.f))*(atB ? -1.f : 1.f);
    const float angle=Degrees(std::atan2(Cross(forward,out).z,Dot(forward,out)));
    if(std::abs(angle)<35.f)return 2;
    return std::abs(angle)>=165.f ? 0 : angle>0 ? 1 : 4;
}

int Network::AvailableTurns(u32 node,const Segment& incoming) const {
    int result=0;
    for(u32 id:SegmentsAt(node))result|=TurnTo(node,incoming,*FindSegment(id));
    return result;
}

size_t Network::ConnectSplineCrossings(u32 onlyRoad) {
    // Intersect the sampled centre curves in XY, then refine on the cubic and check elevation.
    // Rebuild only after a join, since split segments have new IDs and exact sub-curves.
    struct Span {u32 road; Curve curve; std::vector<Vec3> points; Aabb bounds;};
    struct Hit {u32 a=0,b=0;float ta=0,tb=0;};
    std::set<u32> active{onlyRoad};
    size_t joined=0;
    // Imported layouts sometimes have several distinct end nodes at the same mouth.
    // Preserve the existing branch as the owner, including its settings and ID.
    if(!onlyRoad) {
        std::vector<u32> ids;
        for(const auto& node:nodes_)ids.push_back(node.id);
        for(u32 id:ids) {
            const Node* node=FindNode(id);
            if(!node)continue;
            std::vector<u32> group;
            std::set<u32> approaches;
            u32 keep=id; size_t most=0;
            for(const auto& other:nodes_) {
                if(Length(node->position-other.position)>.05f)continue;
                const auto attached=SegmentsAt(other.id);
                size_t count=0;
                for(u32 road:attached)if(!FindSegment(road)->routeOnly) {approaches.insert(road);++count;}
                if(count) {
                    group.push_back(other.id);
                    if(count>most){keep=other.id;most=count;}
                }
            }
            if(approaches.size()<3 || group.size()<2)continue;
            for(u32 other:group)if(other!=keep) {
                for(auto& n:nodes_)if(n.follow==other)n.follow=keep;
                for(auto& face:faceJunctions_)if(face.node==other)face.node=keep;
                MergeNodes(other,keep);
            }
            ++joined;
        }
    }
    for(;;) {
        std::vector<Span> spans;
        for(const auto& road:segments_) {
            if(road.routeOnly)continue;
            Span span{road.id,CurveOf(road)};
            const auto& c=span.curve;
            const int steps=std::clamp(int(std::ceil((Length(c.p1-c.p0)+Length(c.p2-c.p1)+Length(c.p3-c.p2))/3.f)),8,2048);
            for(int i=0;i<=steps;++i)span.points.push_back(c.At(float(i)/steps));
            for(auto p:{c.p0,c.p1,c.p2,c.p3})span.bounds.Add(p);
            spans.push_back(std::move(span));
        }
        Hit hit;
        std::map<u32, std::vector<JunctionEnd>> junctionMouths;
        const auto insideSharedJunction = [&](const Segment& a, float ta, const Segment& b, float tb) {
            for (const u32 id : {a.a, a.b}) {
                if (id != b.a && id != b.b) continue;
                auto [it, inserted] = junctionMouths.try_emplace(id);
                if (inserted) it->second = JunctionEnds(*this, *FindNode(id));
                bool insideA = false, insideB = false;
                for (const auto& end : it->second) {
                    const auto inside = [&](float t) { return end.atStart ? t <= end.trimT : t >= end.trimT; };
                    if (end.segment == a.id) insideA = inside(ta);
                    if (end.segment == b.id) insideB = inside(tb);
                }
                if (insideA && insideB) return true;
            }
            return false;
        };
        for(size_t i=0;i<spans.size() && !hit.a;++i) for(size_t j=i+1;j<spans.size() && !hit.a;++j) {
            const auto& a=spans[i]; const auto& b=spans[j];
            if(onlyRoad && !active.count(a.road) && !active.count(b.road))continue;
            if(a.bounds.min.x>b.bounds.max.x+.02f || b.bounds.min.x>a.bounds.max.x+.02f ||
               a.bounds.min.y>b.bounds.max.y+.02f || b.bounds.min.y>a.bounds.max.y+.02f ||
               a.bounds.min.z>b.bounds.max.z+.75f || b.bounds.min.z>a.bounds.max.z+.75f)continue;
            for(size_t k=1;k<a.points.size() && !hit.a;++k) for(size_t l=1;l<b.points.size() && !hit.a;++l) {
                const auto nearAxis=[](float a0,float a1,float b0,float b1){
                    return std::max(a0,a1)+.02f>=std::min(b0,b1) && std::max(b0,b1)+.02f>=std::min(a0,a1);
                };
                if(!nearAxis(a.points[k-1].x,a.points[k].x,b.points[l-1].x,b.points[l].x) ||
                   !nearAxis(a.points[k-1].y,a.points[k].y,b.points[l-1].y,b.points[l].y)) continue;
                const auto u=a.points[k]-a.points[k-1], v=b.points[l]-b.points[l-1];
                const auto delta=b.points[l-1]-a.points[k-1];
                const float det=Cross(u,v).z;
                if(std::abs(det)<.01f*Length(Horizontal(u))*Length(Horizontal(v))+.000001f)continue;
                float x=Cross(delta,v).z/det, y=Cross(delta,u).z/det;
                if(x<-.002f || x>1.002f || y<-.002f || y>1.002f)continue;
                float ta=(float(k-1)+x)/float(a.points.size()-1),tb=(float(l-1)+y)/float(b.points.size()-1);
                for(int iter=0;iter<4;++iter) {
                    const auto diff=b.curve.At(tb)-a.curve.At(ta);
                    const auto da=a.curve.Tangent(ta),db=b.curve.Tangent(tb);
                    const float d=Cross(da,db).z;
                    if(std::abs(d)<1.e-6f)break;
                    ta=std::clamp(ta+Cross(diff,db).z/d,0.f,1.f);
                    tb=std::clamp(tb+Cross(diff,da).z/d,0.f,1.f);
                }
                const auto pa=a.curve.At(ta),pb=b.curve.At(tb);
                if(Length(Horizontal(pa-pb))>.05f || std::abs(pa.z-pb.z)>.75f)continue;
                const auto snap=[](const Curve& c,Vec3 p,float t){
                    if(Length(p-c.p0)<.25f)return 0.f;
                    if(Length(p-c.p3)<.25f)return 1.f;
                    return t;
                };
                ta=snap(a.curve,pa,ta);tb=snap(b.curve,pb,tb);
                const bool endA=ta<=.00001f || ta>=.99999f, endB=tb<=.00001f || tb>=.99999f;
                if(endA && endB)continue; // The draw tool already snaps road endpoints.
                if (insideSharedJunction(*FindSegment(a.road), ta, *FindSegment(b.road), tb)) continue;
                hit={a.road,b.road,ta,tb};
            }
        }
        if(!hit.a)break;
        const auto split=[&](u32 id,float t) {
            auto* road=FindSegment(id);
            if(t<=.00001f)return road->a;
            if(t>=.99999f)return road->b;
            const u32 node=SplitSegment(id,t);
            if(active.erase(id))for(u32 half:SegmentsAt(node))active.insert(half);
            return node;
        };
        const auto na=split(hit.a,hit.ta),nb=split(hit.b,hit.tb);
        if(!na || !nb || na==nb)break;
        const bool keepB=hit.tb==0.f || hit.tb==1.f;
        const u32 keep=keepB ? nb : na, drop=keepB ? na : nb;
        // Curves may cross twice. Two distinct spline arcs can legitimately share endpoints.
        for(auto& road:segments_) {
            if(road.a==drop)road.a=keep;
            if(road.b==drop)road.b=keep;
        }
        nodes_.erase(nodes_.begin()+NodeIndex(drop));
        FindNode(keep)->hasHeading=false;
        SetDirty();++joined;
    }
    return joined;
}

u32 Network::ExtendEnd(u32 from, float distance) {
    const auto adjacent = SegmentsAt(from);
    if (adjacent.size() != 1 || !std::isfinite(distance) || distance <= 0.1f) return 0;
    auto* previous = FindSegment(adjacent.front());
    const auto curve = CurveOf(*previous);
    const bool fromA = previous->a == from;
    const auto origin = fromA ? curve.p0 : curve.p3;
    const auto inward = (fromA ? curve.p1 : curve.p2) - origin;
    const auto horizontal = Length(Horizontal(inward));
    if (horizontal < 0.0001f) return 0;
    const auto onward = inward * (-1.0f / horizontal);
    const float oldHeading = Degrees(std::atan2(inward.y, inward.x));
    const float width = previous->WidthAt(fromA ? 0.0f : 1.0f);
    const float shift = previous->ShiftAt(fromA ? 0.f : 1.f) * (fromA ? -1.0f : 1.0f);
    const bool race = previous->raceTraffic, routeOnly = previous->routeOnly;
    auto profile = previous->profile;
    const float slope = fromA ? -profile.tieSlopeA : profile.tieSlopeB;
    if (fromA) {
        std::swap(profile.lanesForward, profile.lanesBackward);
        std::swap(profile.sidewalkLeft, profile.sidewalkRight);
        std::swap(profile.wallLeft, profile.wallRight);
        if (profile.poleSides < 2) profile.poleSides = 1 - profile.poleSides;
        profile.bankAngle = -profile.bankAngle;
    }
    profile.tieSlopeA = profile.tieSlopeB = slope;

    // Adding a neighbour changes the automatic heading at the old endpoint.
    // Pin that endpoint to the curve it already had, including its grade.
    (fromA ? previous->directionA : previous->directionB) = oldHeading;
    const u32 tip = AddNode(origin + onward * distance);
    auto* extension = AddSegment(from, tip, profile);
    extension->directionA = Degrees(std::atan2(onward.y, onward.x));
    extension->widthA = extension->widthB = width;
    extension->shift = shift;
    extension->raceTraffic = race;
    extension->routeOnly = routeOnly;
    return tip;
}

void Network::SetNodePitch(u32 id, float degrees) {
    auto* node = FindNode(id);
    if (!node || !std::isfinite(degrees)) return;
    node->hasPitch = true; node->pitch = std::clamp(degrees,-85.f,85.f);
    for (auto segment : SegmentsAt(id)) if (auto* s = FindSegment(segment)) {
        if (s->a == id) s->liftSetA = false; else s->liftSetB = false;
    }
    SetDirty();
}

void Network::SetNodeBank(u32 id, float degrees, float heading) {
    auto* node=FindNode(id);
    if (!node || !std::isfinite(degrees) || !std::isfinite(heading)) return;
    node->bank=std::clamp(degrees,-45.f,45.f);
    node->bankHeading=std::remainder(heading,360.f);
    SetDirty();
}

void Network::SetNodeWidth(u32 id,std::optional<float> width,bool median,u32 road) {
    auto* node=FindNode(id);if(!node || (width && !std::isfinite(*width)))return;
    if(width)*width=std::clamp(*width,median ? 0.f : 1.f,median ? 60.f : 160.f);
    if(!road)(median ? node->medianWidth : node->roadWidth)=width;
    for(auto sid:SegmentsAt(id))if(auto* s=FindSegment(sid)) {
        if(road&&sid!=road)continue;
        auto& end=median ? (s->a==id ? s->medianA : s->medianB) : (s->a==id ? s->widthA : s->widthB);
        end=width;
    }
    SetDirty();
}

void Network::SetNodeStructure(u32 id,std::optional<float> value,bool tunnel,u32 road) {
    auto* node=FindNode(id);if(!node || (value&&!std::isfinite(*value)))return;
    if(value)*value=std::clamp(*value,tunnel ? 3.5f : 0.f,30.f);
    if(!road)(tunnel ? node->tunnelHeight : node->walkWidth)=value;
    for(auto sid:SegmentsAt(id))if(auto* s=FindSegment(sid)) {
        if(road&&sid!=road)continue;
        auto& end=tunnel ? (s->a==id ? s->heightA : s->heightB) : (s->a==id ? s->walkA : s->walkB);
        end=value;
    }
    SetDirty();
}

void Network::SetNodeLanes(u32 id,std::optional<int> forward,std::optional<int> backward,float heading,u32 road) {
    auto* node=FindNode(id);if(!node||!std::isfinite(heading))return;
    if(forward)*forward=std::clamp(*forward,0,7);if(backward)*backward=std::clamp(*backward,0,7);
    if(forward&&backward&&*forward+*backward==0)return;
    for(auto sid:SegmentsAt(id))if(const auto* s=FindSegment(sid)) {
        if(road&&sid!=road)continue;
        const bool same=Dot(CurveOf(*s).Tangent(s->b==id ? 1.f : 0.f),Vec3{std::cos(Radians(heading)),std::sin(Radians(heading)),0})>=0;
        if(forward.value_or(same ? s->profile.lanesForward : s->profile.lanesBackward)+
           backward.value_or(same ? s->profile.lanesBackward : s->profile.lanesForward)==0)return;
    }
    if(!road){node->lanesForward=forward;node->lanesBackward=backward;node->laneHeading=std::remainder(heading,360.f);}
    const Vec3 axis{std::cos(Radians(heading)),std::sin(Radians(heading)),0};
    for(auto sid:SegmentsAt(id))if(auto* s=FindSegment(sid)) {
        if(road&&sid!=road)continue;
        const bool end=s->b==id,same=Dot(CurveOf(*s).Tangent(end ? 1.f : 0.f),axis)>=0;
        (end ? s->forwardB : s->forwardA)=same ? forward : backward;
        (end ? s->backwardB : s->backwardA)=same ? backward : forward;
    }
    SetDirty();
}

std::vector<RoadEdgePoint> Network::DirtRoadEdge(const Segment& road,int side) const {
    const auto curve=CurveOf(road);
    const auto p=road.MeshProfile();
    auto rows=Stations(curve,0,1);
    CrossSections(road,p,rows);
    ApplyBanking(road.profile,curve,rows,EaseBankAt(road,road.a),EaseBankAt(road,road.b),
                 NodeBankAt(road,road.a),NodeBankAt(road,road.b));
    std::vector<RoadEdgePoint> edge;
    for (const auto& row:rows) {
        const float offset=road.ShiftAt(row.t)+row.Across(side*p.Edge(side),p.HalfRoad());
        edge.push_back({row.t,row.At(offset,p.Walk(side) ? p.sidewalkHeight : 0.f)});
    }
    return edge;
}

// Order a simple chain or cycle by shared nodes. Unconnected sides keep the
// artist's click order, with a free connector across each gap.
std::vector<DirtSide> Network::DirtSelection(const std::vector<DirtPick>& picks) const {
    std::map<u32,std::vector<size_t>> at;
    std::set<u32> seen;
    for (size_t i=0;i<picks.size();++i) {
        const auto* s=FindSegment(picks[i].road);
        if (!s || s->routeOnly || !seen.insert(s->id).second) return {};
        at[s->a].push_back(i);at[s->b].push_back(i);
    }
    if (picks.empty()) return {};
    const auto& first=*FindSegment(picks.front().road);
    u32 start=first.a;
    bool simple=true;
    for (const auto& [node,adjacent]:at) {
        if (adjacent.size()==1) start=node;
        if (adjacent.size()>2) simple=false;
    }
    std::vector<DirtSide> sides;
    auto node=start;
    std::set<size_t> used;
    while (simple) {
        const auto& adjacent=at.at(node);
        const auto it=std::find_if(adjacent.begin(),adjacent.end(),[&](size_t i){return !used.count(i);});
        if (it==adjacent.end()) break;
        used.insert(*it);
        const auto& pick=picks[*it];const auto& road=*FindSegment(pick.road);
        const bool forward=road.a==node;
        sides.push_back({road.id,pick.side,float(!forward),float(forward)});
        node=forward ? road.b : road.a;
    }
    if (sides.size()==picks.size()) {
        if (node==start && sides.size()>1) {
            // Signed area of the actual spline (also works with a two-arc loop).
            double area=0;
            for (const auto& side:sides) {
                const auto c=CurveOf(*FindSegment(side.road));auto a=c.At(side.from);
                for (int k=1;k<=32;++k) {
                    const auto b=c.At(side.from+(side.to-side.from)*float(k)/32);
                    area+=double(a.x)*b.y-double(b.x)*a.y;a=b;
                }
            }
            for (auto& s:sides) s.side=(area>0 ? -1 : 1)*(s.to>s.from ? 1 : -1);
        }
        return sides;
    }
    sides.clear();
    for (size_t i=0;i<picks.size();++i) {
        const auto& road=*FindSegment(picks[i].road);
        const auto prev=i ? CurveOf(*FindSegment(sides.back().road)).At(sides.back().to)
                          : CurveOf(*FindSegment(picks[1].road)).At(picks[1].t);
        const bool aNear=Length(FindNode(road.a)->position-prev)<Length(FindNode(road.b)->position-prev);
        const bool reverse=i ? !aNear : aNear;
        sides.push_back({road.id,picks[i].side,float(reverse),float(!reverse)});
    }
    return sides;
}

namespace {
// Keep centimetre accuracy in all three axes, including crests on a straight road.
void SimplifyDirtEdge(std::vector<Vec3>& points) {
    if (points.size()<3) return;
    std::vector<bool> keep(points.size());
    keep.front()=keep.back()=true;
    std::vector<std::pair<size_t,size_t>> spans{{0,points.size()-1}};
    while (!spans.empty()) {
        const auto [a,b]=spans.back();spans.pop_back();
        const auto chord=points[b]-points[a];
        const float length2=Dot(chord,chord);
        float worst=.01f*.01f;
        size_t split=a;
        for (size_t i=a+1;i<b;++i) {
            const auto offset=points[i]-points[a];
            const float t=length2 ? std::clamp(Dot(offset,chord)/length2,0.f,1.f) : 0.f;
            const auto residual=offset-chord*t;
            const float distance2=Dot(residual,residual);
            if (distance2>worst) {worst=distance2;split=i;}
        }
        if (split!=a) {
            keep[split]=true;
            spans.emplace_back(a,split);spans.emplace_back(split,b);
        }
    }
    size_t count=0;
    for (size_t i=0;i<points.size();++i) if (keep[i]) points[count++]=points[i];
    points.resize(count);
}

u32 DirtEndNode(const Segment& road,float t) {return t==0 ? road.a : t==1 ? road.b : 0;}

// Where two offset edges meet on the inside of a bend, end both polylines at
// their crossing instead of laying dirt over the corner of the road.
void JoinDirtEdges(std::vector<Vec3>& a,std::vector<Vec3>& b) {
    for (size_t i=a.size()-1;i>0;--i) for (size_t j=0;j+1<b.size();++j) {
        const auto u=a[i]-a[i-1],v=b[j+1]-b[j],d=b[j]-a[i-1];
        const float den=Cross(u,v).z;
        if (std::abs(den)<1e-6f) continue;
        const float t=Cross(d,v).z/den,s=Cross(d,u).z/den;
        if (t<0 || t>1 || s<0 || s>1) continue;
        const auto joint=(a[i-1]+u*t+b[j]+v*s)*.5f;
        a.resize(i);a.push_back(joint);b.erase(b.begin(),b.begin()+j);b.front()=joint;
        return;
    }
}
}

// Interpolate editable offsets relative to the chord, so road endpoint edits
// carry their boundary nodes with them. Endpoints stay on the road shoulder.
Vec3 DirtSide::Offset(float t) const {
    const Vec3 base=bend*(4*t*(1-t));
    if (knots.empty()) return base;
    const int last=int(knots.size())+1;
    const auto node=[&](int i) {return i==0 ? DirtKnot{0,{}} : i==last ? DirtKnot{1,{}} : knots[i-1];};
    const auto slope=[&](int a,int b) {
        const auto p=node(a),q=node(b);
        return (q.offset-p.offset)*(1.f/(q.t-p.t));
    };
    const auto tangent=[&](int i) {
        if (i==0) return slope(0,1)*2.f-slope(0,2);
        if (i==last) return slope(i-1,i)*2.f-slope(i-2,i);
        return slope(i-1,i+1);
    };
    const int i=int(std::lower_bound(knots.begin(),knots.end(),t,
        [](const DirtKnot& knot,float u){return knot.t<u;})-knots.begin());
    const auto a=node(i),b=node(i+1);const float span=b.t-a.t;
    const float f=(t-a.t)/span,g=1-f;
    return base+a.offset*(g*g*(1+2*f))+b.offset*(f*f*(3-2*f))+
           tangent(i)*(span*f*g*g)-tangent(i+1)*(span*f*f*g);
}

DirtBoundary Network::DirtShape(const DirtArea& area) const {
    DirtBoundary shape;
    for (const auto& s:area.sides) {
        const auto* road=FindSegment(s.road);
        if (!road || road->routeOnly) return {};
        const auto samples=DirtRoadEdge(*road,s.side);
        if (samples.size()<2) return {};
        const auto point=[&](float t) {
            auto b=std::lower_bound(samples.begin()+1,samples.end(),t,[](const auto& r,float value){return r.t<value;});
            if (b==samples.end()) return samples.back().point;
            const auto& a=*(b-1);
            return a.point+(b->point-a.point)*std::clamp((t-a.t)/std::max(.000001f,b->t-a.t),0.f,1.f);
        };
        const float low=std::min(s.from,s.to),high=std::max(s.from,s.to);
        auto& edge=shape.edges.emplace_back();
        edge.push_back(point(low));
        for (const auto& row:samples) if (row.t>low && row.t<high) edge.push_back(row.point);
        edge.push_back(point(high));
        SimplifyDirtEdge(edge);
        if (s.from>s.to) std::reverse(edge.begin(),edge.end());
    }
    const size_t n=shape.edges.size();
    if (n<2) return shape;
    shape.closed=true;
    std::vector<bool> joined(n);
    for (size_t i=0;i<n;++i) {
        const size_t j=(i+1)%n;
        const auto& a=area.sides[i];const auto& b=area.sides[j];
        const u32 end=DirtEndNode(*FindSegment(a.road),a.to);
        joined[i]=end && end==DirtEndNode(*FindSegment(b.road),b.from);
        if (joined[i]) JoinDirtEdges(shape.edges[i],shape.edges[j]);
        else shape.closed=false;
    }
    for (size_t i=0;i<n;++i) {
        const auto& edge=shape.edges[i];const auto a=edge.back(),b=shape.edges[(i+1)%n].front();
        shape.outline.insert(shape.outline.end(),edge.begin(),edge.end());
        auto& link=shape.links.emplace_back();
        auto& params=shape.linkParameters.emplace_back();
        if (joined[i] || Length(b-a)<.001f) continue;
        const auto& side=area.sides[i];
        link.push_back(a);params.push_back(0);
        float start=0;
        for (size_t j=0;j<=side.knots.size();++j) {
            const float end=j<side.knots.size() ? side.knots[j].t : 1.f;
            const Vec3 left=side.Offset(start),right=side.Offset(end);
            float deviation=0;
            for (float u:{.25f,.5f,.75f})
                deviation=std::max(deviation,Length(side.Offset(start+(end-start)*u)-left-(right-left)*u));
            const int steps=std::clamp(int(std::ceil(std::sqrt(deviation*32.f))),1,128);
            for (int k=1;k<=steps;++k) {
                const float t=k==steps ? end : start+(end-start)*float(k)/steps;
                link.push_back(a+(b-a)*t+side.Offset(t));params.push_back(t);
                if (t<1) shape.outline.push_back(link.back());
            }
            start=end;
        }
    }
    shape.triangles=TriangulateOutline(shape.outline,true);
    return shape;
}

u32 Network::StoreDirtArea(DirtArea area) {
    if (area.sides.size()<2 || area.texture.empty() || area.texture.find_first_of(" \t\r\n")!=std::string::npos ||
        (area.surface!=8 && area.surface!=9 && area.surface!=kSurfaceRoad && area.surface!=kSurfaceGrass)) return 0;
    for (const auto& side:area.sides) if ((side.side!=-1 && side.side!=1) || !std::isfinite(Length(side.bend)) ||
        !(side.from>=0 && side.from<=1 && side.to>=0 && side.to<=1)) return 0;
    if (!(area.wallHeight>=.1f && area.wallHeight<=100 && area.wallThickness>=.05f && area.wallThickness<=20) ||
        area.wallTexture.empty() || area.wallTexture.find_first_of(" \t\r\n")!=std::string::npos) return 0;
    for (const auto& side:area.sides) {
        float previous=0;
        for (const auto& k:side.knots) {
            if (!(k.t>previous && k.t<1) || !std::isfinite(Length(k.offset))) return 0;
            previous=k.t;
        }
    }
    if (DirtShape(area).triangles.empty()) return 0;
    const auto id=area.id;
    if (id) {
        auto it=std::find_if(dirtAreas_.begin(),dirtAreas_.end(),[&](const auto& a){return a.id==id;});
        if (it==dirtAreas_.end()) return 0;
        *it=std::move(area);
    } else {area.id=nextId_++;dirtAreas_.push_back(std::move(area));}
    SetDirty();return id ? id : dirtAreas_.back().id;
}

void Network::RemoveDirtArea(u32 id) {
    dirtAreas_.erase(std::remove_if(dirtAreas_.begin(),dirtAreas_.end(),[&](const auto& a){return a.id==id;}),dirtAreas_.end());
    SetDirty();
}

u32 Network::AddCollisionLine(CollisionLine line) {
    if(!std::isfinite(line.height)||line.height<.1f||line.height>100||
        !std::isfinite(line.offset)||std::abs(line.offset)>50||
        !std::isfinite(line.snapDistance)||line.snapDistance<0||line.snapDistance>10)return 0;
    if(line.road ? !FindSegment(line.road) : line.points.size()<2)return 0;
    for(const auto& p:line.points)if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z))return 0;
    for(size_t i=1;i<line.points.size();++i)if(Length(Horizontal(line.points[i]-line.points[i-1]))<.001f)return 0;
    line.side=line.side<0 ? -1 : 1;line.id=nextId_++;const auto id=line.id;
    collisionLines_.push_back(std::move(line));SetDirty();return id;
}

CollisionLine* Network::FindCollisionLine(u32 id) {
    for(auto& line:collisionLines_)if(line.id==id)return &line;return nullptr;
}

void Network::RemoveCollisionLine(u32 id) {
    collisionLines_.erase(std::remove_if(collisionLines_.begin(),collisionLines_.end(),[=](const auto& line){return line.id==id;}),collisionLines_.end());SetDirty();
}

std::vector<Vec3> Network::CollisionLinePoints(const CollisionLine& line,bool joined) const {
    if(!line.road) {
        auto out=line.points;
        if(joined)for(size_t i=0;i<out.size();++i)if(i<line.shifts.size()) {
            const auto d=HorizontalDirection(line.points[std::min(i+1,out.size()-1)]-line.points[i ? i-1 : 0]);
            out[i]=out[i]+Vec3{d.y,-d.x,0}*line.shifts[i];
        }
        return out;
    }
    const auto* s=FindSegment(line.road);if(!s)return {};
    auto stations=Stations(CurveOf(*s),0,1);
    ApplyBanking(s->profile,CurveOf(*s),stations,EaseBankAt(*s,s->a),EaseBankAt(*s,s->b),NodeBankAt(*s,s->a),NodeBankAt(*s,s->b));
    std::vector<Vec3> out;out.reserve(stations.size());
    for(size_t i=0;i<stations.size();++i) {
        const auto& at=stations[i];const bool walk=line.side<0 ? s->profile.Walk(-1) : s->profile.Walk(1);
        const float shift=joined&&i<line.shifts.size() ? line.shifts[i] : 0;
        const float lateral=s->ShiftAt(at.t)+line.side*(s->WidthAt(at.t)*.5f+(walk ? s->WalkAt(at.t) : 0)+line.offset+shift);
        out.push_back(at.At(lateral,walk ? s->profile.sidewalkHeight : 0));
    }
    return out;
}

void Network::ResolveCollisionLines(const WallQuery& query) {
    collisionLines_.erase(std::remove_if(collisionLines_.begin(),collisionLines_.end(),[&](const auto& line){return line.road&&!FindSegment(line.road);}),collisionLines_.end());
    for(auto& line:collisionLines_) {
        if(!line.snapObjects||!query) {line.shifts.clear();continue;}
        const auto points=CollisionLinePoints(line,false);if(points.size()<2)continue;
        line.shifts.assign(points.size(),0);
        for(size_t i=0;i<points.size();++i) {
            const auto d=HorizontalDirection(points[std::min(i+1,points.size()-1)]-points[i ? i-1 : 0]);
            const Vec3 right{d.y,-d.x,0};
            float best=line.snapDistance+1;int sign=line.side;
            for(int side:{-1,1}) {
                if(line.road&&side!=line.side)continue;
                float distance=0;
                if(query(points[i],right*float(side),line.snapDistance,line.height,distance)&&
                    distance>=0&&distance<=line.snapDistance&&distance<best){best=distance;sign=side;}
            }
            if(best<=line.snapDistance)line.shifts[i]=best*(line.road ? 1.f : float(sign));
        }
    }
}

void Network::SyncProfileToNodes(u32 id,const RoadProfile& before,unsigned fields) {
    auto* s=FindSegment(id);if(!s)return;
    s->profile.SetWallStyle(s->profile.wallStyle);
    const auto p=s->profile;
    if(p.laneWidth!=before.laneWidth)fields|=LaneWidth;
    if(p.lanesForward!=before.lanesForward)fields|=ForwardLanes;
    if(p.lanesBackward!=before.lanesBackward)fields|=BackwardLanes;
    if(p.medianType!=before.medianType||p.medianWidth!=before.medianWidth)fields|=MedianWidth;
    if(p.sidewalkWidth!=before.sidewalkWidth)fields|=WalkWidth;
    if(p.tunnelClearance!=before.tunnelClearance)fields|=TunnelHeight;
    if(p.bankMode!=before.bankMode||p.bankAngle!=before.bankAngle||p.bankMax!=before.bankMax||p.designSpeed!=before.designSpeed)fields|=Bank;
    if(p.tieSlopeA!=before.tieSlopeA)fields|=TieBankA;
    if(p.tieSlopeB!=before.tieSlopeB)fields|=TieBankB;
    const auto curve=CurveOf(*s);
    for(bool end:{false,true}) {
        const u32 node=end ? s->b : s->a;
        const u32 scope=SegmentsAt(node).size()>=3 ? id : 0;
        const auto tangent=curve.Tangent(end ? 1.f : 0.f);
        const float heading=Degrees(std::atan2(tangent.y,tangent.x));
        if(fields&(ForwardLanes|BackwardLanes))SetNodeLanes(node,
            fields&ForwardLanes ? p.lanesForward : s->Forward(end),
            fields&BackwardLanes ? p.lanesBackward : s->Backward(end),heading,scope);
        if(fields&MedianWidth) {
            const float oldMedian=s->MedianAt(end ? 1.f : 0.f),oldWidth=s->WidthAt(end ? 1.f : 0.f);
            SetNodeWidth(node,p.MedianWidth(),true,scope);
            if(end ? s->widthB.has_value() : s->widthA.has_value())SetNodeWidth(node,oldWidth+p.MedianWidth()-oldMedian,false,scope);
        }
        if(fields&(LaneWidth|ForwardLanes|BackwardLanes))
            SetNodeWidth(node,(s->Forward(end)+s->Backward(end))*p.laneWidth+s->MedianAt(end ? 1.f : 0.f),false,scope);
        if(fields&WalkWidth)SetNodeStructure(node,p.sidewalkWidth,false,scope);
        if(fields&TunnelHeight)SetNodeStructure(node,p.tunnelClearance,true,scope);
        if(fields&Bank) {
            if(p.bankMode==2)SetNodeBank(node,p.bankAngle,heading);
            else if(auto* n=FindNode(node))n->bank.reset();
        }
        if(fields&(end ? TieBankB : TieBankA))
            SetNodeBank(node,Degrees(std::atan(end ? p.tieSlopeB : p.tieSlopeA)),heading);
    }
    if(fields)SetDirty();
}

size_t Network::SetStructures(const std::set<u32>& selection,std::optional<int> tunnel,std::optional<int> slab) {
    if((tunnel&&(*tunnel<0||*tunnel>2))||(slab&&(*slab<0||*slab>2)))return 0;
    size_t changed=0;
    for(auto id:selection)if(auto* s=FindSegment(id)) {
        auto& p=s->profile;bool edit=false;
        if(tunnel){edit|=p.tunnelStyle!=*tunnel;p.tunnelStyle=*tunnel;}
        if(slab){edit|=p.bridge!=(*slab!=0);p.bridge=*slab!=0;
            if(*slab){edit|=p.deckStyle!=*slab-1;p.deckStyle=*slab-1;}}
        changed+=edit;
    }
    if(changed)SetDirty();return changed;
}

bool Network::SetOneWay(u32 id,bool forward) {
    auto* s=FindSegment(id);if(!s)return false;
    const int a=s->Forward(false)+s->Backward(false),b=s->Forward(true)+s->Backward(true);
    if(a<1||b<1||a>7||b>7)return false;
    const auto curve=CurveOf(*s);const int count=s->profile.Lanes();
    s->profile.lanesForward=forward ? count : 0;s->profile.lanesBackward=forward ? 0 : count;
    for(bool end:{false,true}) {
        const int n=end ? b : a;const auto d=curve.Tangent(end ? 1.f : 0.f);
        const auto node=end ? s->b : s->a;
        SetNodeLanes(node,forward ? n : 0,forward ? 0 : n,Degrees(std::atan2(d.y,d.x)),SegmentsAt(node).size()>=3 ? id : 0);
    }
    SetDirty();return true;
}

namespace {
// Keep the old spline at an endpoint when a new neighbour changes its automatic tangent.
void PinBranchHandle(Segment& road, u32 node, const Curve& curve) {
    const bool end = road.b == node;
    const Vec3 handle = end ? curve.p2 - curve.p3 : curve.p1 - curve.p0;
    (end ? road.directionB : road.directionA) = Degrees(std::atan2(handle.y, handle.x));
    (end ? road.handleB : road.handleA) = Length(Horizontal(handle));
    (end ? road.liftSetB : road.liftSetA) = true;
    (end ? road.liftB : road.liftA) = handle.z;
}

// Keep the median and the unedited side in place as outside lanes appear or disappear.
void AdjustBranchLanes(Segment& road, u32 at, int forward, int backward) {
    const bool end = road.b == at;
    const float t = end ? 1.f : 0.f;
    const float lane = road.LaneWidthAt(t);
    const float width = road.WidthAt(t) + (forward + backward) * lane;
    const float shiftA = road.shift, shiftB = road.ShiftAt(1);
    (end ? road.forwardB : road.forwardA) = road.Forward(end) + forward;
    (end ? road.backwardB : road.backwardA) = road.Backward(end) + backward;
    (end ? road.widthB : road.widthA) = width;
    const float delta = (forward - backward) * lane * .5f;
    road.shift = shiftA + (end ? 0.f : delta);
    road.shiftB = shiftB + (end ? delta : 0.f);
}

u32 OtherHalf(const Network& net, u32 joint, u32 originalEnd, bool beyond) {
    for (u32 id : net.SegmentsAt(joint)) {
        const auto& s = *net.FindSegment(id);
        if ((s.a != originalEnd && s.b != originalEnd) == beyond) return id;
    }
    return 0;
}

// Distance is measured along the 3D centreline, also on a curve or a grade.
u32 SplitAtDistance(Network& net, u32 roadId, u32 from, float distance) {
    const auto& s = *net.FindSegment(roadId);
    const auto stations = Stations(net.CurveOf(s), 0, 1);
    if (stations.size() < 2 || distance <= 0 || distance >= stations.back().distance - .1f) return 0;
    const float d = s.a == from ? distance : stations.back().distance - distance;
    const auto hi = std::lower_bound(stations.begin()+1, stations.end(), d,
        [](const Station& st,float value){return st.distance < value;});
    const auto& lo = *(hi-1);
    const float t = lo.t + (hi->t-lo.t)*(d-lo.distance)/(hi->distance-lo.distance);
    return net.SplitSegment(roadId,t);
}
} // namespace

bool Network::SplitBranchMouths(u32 hub) {
    Network draft = *this;
    bool split = false;
    for (u32 id : SegmentsAt(hub)) {
        auto* ramp = draft.FindSegment(id);
        const auto arm = ramp->ArmAt(hub);
        if (arm != BranchArm::Ramp && arm != BranchArm::MergeRamp) continue;
        const bool end = ramp->b == hub;
        if (draft.FindNode(end ? ramp->a : ramp->b)->branchMouth) continue;
        const auto original = draft.CurveOf(*ramp);
        auto frames = Stations(original, 0, 1);
        if (frames.size() < 2 || frames.back().distance < 3.f) return false;
        ApplyBanking(ramp->profile, original, frames, draft.EaseBankAt(*ramp,ramp->a),
                     draft.EaseBankAt(*ramp,ramp->b),draft.NodeBankAt(*ramp,ramp->a),draft.NodeBankAt(*ramp,ramp->b));
        // Move the actual spline ends onto the visible lane before subdivision.
        // The new cross-section node and its curve handles then lie on the deck.
        for (int i = 0; i < 2; ++i) {
            const auto& st = i ? frames.back() : frames.front();
            ramp->branchAnchor[i] = ramp->branchAnchor[i] + (st.At(ramp->ShiftAt(float(i)),0) - st.point);
        }
        ramp->shift = 0;
        ramp->shiftB.reset();
        const float distance = std::min(frames.back().distance * .35f, std::max(10.f, ramp->WidthAt(float(end)) * 3.f));
        const u32 mouth = SplitAtDistance(draft, id, hub, distance);
        if (!mouth) return false;
        draft.FindNode(mouth)->branchMouth = true;
        split = true;
    }
    if (split) ReplaceLayout(std::move(draft));
    return split;
}

u32 Network::CreateBranch(u32 root, u32 reference, const BranchOptions& options, std::wstring& error) {
    error.clear();
    const auto reject = [&](const wchar_t* message)->u32 { error=message; return 0; };
    const auto* selected = FindSegment(reference);
    const auto adjacent = SegmentsAt(root);
    if (!selected || (selected->a!=root && selected->b!=root) || adjacent.size()>2 || selected->routeOnly)
        return reject(L"本線の端点または中間ノードを選んでください。");
    if (FindNode(root)->follow || FindGameJunction(root) ||
        std::any_of(nodes_.begin(),nodes_.end(),[&](const Node& n){return n.follow==root;}) ||
        std::any_of(faceJunctions_.begin(),faceJunctions_.end(),[&](const auto& j){return j.node==root;}))
        return reject(L"既存の接続口です。その手前の本線ノードを選んでください。");
    if (!options.forward && !options.backward) return reject(L"分岐を作る方向を選んでください。");
    if (options.mergeLane && (!std::isfinite(options.length) || !std::isfinite(options.taper) ||
        options.taper<5 || options.length-options.taper<5 || options.length>2000))
        return reject(L"合流車線は全長2000 m以内で、並走区間とすり付け区間を各5 m以上にしてください。");

    const Segment source=*selected;
    const bool fromB=source.b==root;
    const int up=int(options.forward), down=int(options.backward);
    const int required=options.mergeLane ? 1 : 2;
    if ((up && source.Forward(fromB)<required) || (down && source.Backward(fromB)<required))
        return reject(options.mergeLane ? L"選択方向に本線の車線がありません。" : L"外側の車線を分けるには、選択方向に2車線以上必要です。");
    const auto sourceCurve=CurveOf(source);
    const Vec3 tangent=sourceCurve.Tangent(fromB ? 1.f : 0.f)*(fromB ? 1.f : -1.f);
    if (Length(Horizontal(tangent))<.01f) return reject(L"道路端の接線が短すぎます。カーブハンドルを調整してください。");

    // Build on a copy, including any intermediate spline splits. A rejected length
    // or lane count must leave the current project and its undo history untouched.
    Network draft=*this;
    PinBranchHandle(*draft.FindSegment(reference),root,sourceCurve);
    u32 through=0;
    if (adjacent.size()==1) {
        const float distance=(options.mergeLane ? options.length : 0.f)+75.f;
        const auto farNode=draft.AddNode(FindNode(root)->position+Normalize(tangent)*distance);
        RoadProfile profile=source.profile;
        profile.lanesForward=source.Forward(fromB); profile.lanesBackward=source.Backward(fromB);
        profile.laneWidth=source.LaneWidthAt(fromB); profile.medianWidth=source.MedianAt(fromB);
        profile.sidewalkWidth=source.WalkAt(fromB); profile.tunnelClearance=source.HeightAt(fromB);
        profile.guideSign=false;
        auto* s=draft.AddSegment(fromB ? root : farNode, fromB ? farNode : root, profile);
        through=s->id;
        s->shift=source.ShiftAt(fromB); s->raceTraffic=source.raceTraffic;
        s->widthA=s->widthB=source.WidthAt(fromB);
        const auto linear=draft.FindNode(s->b)->position-draft.FindNode(s->a)->position;
        const float heading=Degrees(std::atan2(linear.y,linear.x));
        s->directionA=heading; s->directionB=heading+180.f;
        s->liftSetA=s->liftSetB=true; s->liftA=linear.z/3.f; s->liftB=-s->liftA;
    } else {
        through=adjacent[0]==reference ? adjacent[1] : adjacent[0];
        if (FindSegment(through)->routeOnly) return reject(L"接続先には路面を持つ道路が必要です。");
        PinBranchHandle(*draft.FindSegment(through),root,CurveOf(*FindSegment(through)));
    }
    const Segment next=*draft.FindSegment(through);
    const bool aligned=(next.a==root)==fromB;
    const int f=aligned ? up : down, b=aligned ? down : up;
    if ((f && next.Forward(next.b==root)<required) || (b && next.Backward(next.b==root)<required))
        return reject(L"接続先の本線に必要な車線数がありません。");

    // An entrance needs the full-width auxiliary lane downstream of its nose.
    // At the opposite end of a spline, the same travel direction points the other way.
    const bool noseAtStart=options.mergeLane && ((options.forward ? fromB : !fromB)==options.entrance);
    u32 hub=root, approach=reference;
    if (options.mergeLane) {
        if (next.MaxForward()+f>8 || next.MaxBackward()+b>8 || next.MaxForward()+next.MaxBackward()+f+b>15)
            return reject(L"合流車線を含めると交通網の車線数上限を超えます。");
        // Cut from the farthest point first so both distances refer to the original spline.
        const u32 limit=SplitAtDistance(draft,through,root,options.length);
        if (!limit) return reject(L"接続先の道路が合流車線の全長より短いため、全長を短くするか端点を選んでください。");
        const u32 run=OtherHalf(draft,limit,root,false);
        const float fromStart=noseAtStart ? options.length-options.taper : options.taper;
        const u32 joint=SplitAtDistance(draft,run,root,fromStart);
        if (!joint) return reject(L"すり付け区間を道路上に配置できません。");
        const u32 narrowEnd=noseAtStart ? limit : root;
        auto* taper=draft.FindSegment(OtherHalf(draft,joint,root,noseAtStart));
        AdjustBranchLanes(*taper,joint,f,b);
        AdjustBranchLanes(*taper,narrowEnd,0,0);
        hub=noseAtStart ? root : limit;
        through=noseAtStart ? reference : OtherHalf(draft,limit,joint,true);
        approach=OtherHalf(draft,joint,root,!noseAtStart);
        auto* parallel=draft.FindSegment(approach);
        AdjustBranchLanes(*parallel,joint,f,b); AdjustBranchLanes(*parallel,hub,f,b);
    } else {
        auto* main=draft.FindSegment(through);
        const auto farNode=main->a==hub ? main->b : main->a;
        AdjustBranchLanes(*main,hub,-f,-b);
        if (draft.SegmentsAt(farNode).size()==1 && (!f || main->Forward(main->b==farNode)>=2) &&
            (!b || main->Backward(main->b==farNode)>=2)) AdjustBranchLanes(*main,farNode,-f,-b);
    }

    const Segment main=*draft.FindSegment(through), trunk=*draft.FindSegment(approach);
    const auto mainCurve=draft.CurveOf(main);
    const Vec3 outgoing=mainCurve.Tangent(main.a==hub ? 0.f : 1.f)*(main.a==hub ? 1.f : -1.f);
    const Vec3 along=HorizontalDirection(outgoing), right=RightOf(along);
    const auto centre=draft.FindNode(hub)->position;
    const bool trunkEnd=trunk.b==hub;
    // Preserve the through spline as its old degree-two node becomes a fork.
    PinBranchHandle(*draft.FindSegment(through),hub,mainCurve);
    const auto trunkCurve=draft.CurveOf(trunk);
    PinBranchHandle(*draft.FindSegment(approach),hub,trunkCurve);
    const auto noseTangent=trunkCurve.Tangent(trunkEnd ? 1.f : 0.f)*(trunkEnd ? 1.f : -1.f);
    const float noseHeading=Degrees(std::atan2(noseTangent.y,noseTangent.x));
    draft.FindSegment(through)->branchArms[main.b==hub]=BranchArm::Through;
    draft.FindSegment(approach)->branchArms[trunkEnd]=BranchArm::Approach;
    for (bool ascending : {true,false}) {
        if (!(ascending ? up : down)) continue;
        const bool outward=(ascending==fromB)!=noseAtStart;
        const bool forwardLane=outward==trunkEnd;
        const int lane=forwardLane ? trunk.MaxBackward()+trunk.Forward(trunkEnd)-1
                                   : trunk.MaxBackward()-trunk.Backward(trunkEnd);
        const float offset=(trunk.ShiftAt(trunkEnd)+trunk.LaneCentreAt(lane,float(trunkEnd)))*(trunkEnd ? 1.f : -1.f);
        const float side=outward ? 1.f : -1.f;
        constexpr float reach=65.f;
        const float spread=std::max(16.f,main.profile.laneWidth*3);
        const float grade=outgoing.z/std::max(.01f,Length(Horizontal(outgoing)));
        const u32 tip=draft.AddNode(centre+along*reach+right*(offset+side*spread)+Vec3{0,0,reach*grade});
        RoadProfile p=trunk.profile;
        p.lanesForward=1; p.lanesBackward=0; p.laneWidth=trunk.LaneWidthAt(trunkEnd);
        p.medianType=0; p.medianTexture.clear(); p.centrePostModel.clear(); p.guideSign=false;
        if (!forwardLane) {
            std::swap(p.wallLeft,p.wallRight); std::swap(p.sidewalkLeft,p.sidewalkRight);
            p.bankAngle=-p.bankAngle;
            if(p.poleSides<2)p.poleSides=1-p.poleSides;
        }
        if(p.poleSides==4)p.poleSides=0;
        auto* ramp=draft.AddSegment(outward ? hub : tip,outward ? tip : hub,p);
        ramp->raceTraffic=trunk.raceTraffic;
        const bool atB=ramp->b==hub;
        (atB ? ramp->widthB : ramp->widthA)=p.laneWidth;
        (atB ? ramp->medianB : ramp->medianA)=0;
        (atB ? ramp->forwardB : ramp->forwardA)=1;
        (atB ? ramp->backwardB : ramp->backwardA)=0;
        ramp->branchArms[atB]=options.mergeLane ? BranchArm::MergeRamp : BranchArm::Ramp;
        ramp->shift=atB ? 0.f : offset;
        ramp->shiftB=atB ? -offset : 0.f;
        // Part at the nose, then run parallel to the through road at the editable tip.
        const auto heading=Degrees(std::atan2(along.y,along.x));
        // Keep the two lane centres coincident at the nose, including wide medians.
        // Rotating this tangent would swing the entire lateral offset around the hub.
        (atB ? ramp->directionB : ramp->directionA)=noseHeading;
        (atB ? ramp->directionA : ramp->directionB)=heading+180.f;
    }
    auto* junction=draft.FindNode(hub);
    junction->junctionStyle=2; junction->junctionLength=15.f;
    if (!draft.SplitBranchMouths(hub)) return reject(L"分岐の接続口を配置できませんでした。");
    ReplaceLayout(std::move(draft));
    return hub;
}

bool Network::BranchLaneAllows(u32 node,const Segment& incoming,int ordinal,const Segment& exit) const {
    const auto in=incoming.ArmAt(node),out=exit.ArmAt(node);
    if(in==BranchArm::None || out==BranchArm::None)return true;
    if(in!=BranchArm::Approach)return out==BranchArm::Approach;
    const auto isRamp=[](BranchArm a){return a==BranchArm::Ramp || a==BranchArm::MergeRamp;};
    const auto outgoingRamp=[&](const Segment& s){return isRamp(s.ArmAt(node)) && (s.a==node ? s.Forward(false) : s.Backward(true))>0;};
    const bool end=incoming.b==node;
    if(ordinal!=(end ? incoming.Forward(true) : incoming.Backward(false))-1)return out==BranchArm::Through;
    if(outgoingRamp(exit))return true;
    for(u32 id:SegmentsAt(node))if(outgoingRamp(*FindSegment(id)))return false;
    return out==BranchArm::Through;
}

bool Network::HighwayJunction(u32 id) const {
    const auto* node=FindNode(id);const auto around=SegmentsAt(id);
    if(!node || around.size()<3 || node->junctionStyle==1)return false;
    if(node->junctionStyle==2)return true;
    if(around.size()!=3)return false;
    std::array<Vec3,3> directions;
    for(size_t i=0;i<3;++i){const auto* s=FindSegment(around[i]);if(s->routeOnly)return false;
        const auto c=CurveOf(*s);directions[i]=HorizontalDirection(s->a==id ? c.Tangent(0) : c.Tangent(1)*-1.f);}
    for(int i=0;i<3;++i)for(int j=i+1;j<3;++j)if(Dot(directions[i],directions[j])>std::cos(Radians(60.f)))return true;
    return false;
}

size_t Network::SmoothRoads(const std::set<u32>& selection,bool grade,bool bank,bool height) {
    if(!grade&&!bank&&!height)return 0;
    struct Target{u32 id;float heading,pitch,bank,z;};std::vector<Target> targets;
    const Network before=*this;
    std::map<u32,float> heights;
    const auto editable=[&](const Node& node) {
        const auto around=before.SegmentsAt(node.id);
        // Anchors/followers belong to another connection; do not disturb it.
        return around.size()==2&&selection.count(around[0])&&selection.count(around[1])&&
            !node.follow&&!before.FindGameJunction(node.id)&&
            std::none_of(before.Nodes().begin(),before.Nodes().end(),[&](const Node& n){return n.follow==node.id;});
    };
    if(height)for(const auto& node:before.Nodes())if(editable(node)) {
        const auto around=before.SegmentsAt(node.id);
        const auto* a=before.FindSegment(around[0]);const auto* b=before.FindSegment(around[1]);
        const auto& p=before.FindNode(a->a==node.id ? a->b : a->a)->position;
        const auto& q=before.FindNode(b->a==node.id ? b->b : b->a)->position;
        const double left=Length(Horizontal(p-node.position)),right=Length(Horizontal(q-node.position));
        if(left<.01||right<.01)continue;
        // Length-weighted relaxation preserves a constant grade with uneven
        // node spacing. Simultaneous updates avoid traversal-order bias.
        const double line=(p.z*right+q.z*left)/(left+right);
        heights[node.id]=float(node.position.z+(line-node.position.z)*.5);
    }
    const auto elevation=[&](const Node& n){auto it=heights.find(n.id);return it==heights.end() ? n.position.z : it->second;};
    for(const auto& node:before.Nodes()) {
        const auto around=before.SegmentsAt(node.id);
        // Keep the selection boundary and ambiguous branch junctions unchanged.
        if(!editable(node))continue;
        const auto* reference=before.FindSegment(around[0]);
        const auto tangent=before.CurveOf(*reference).Tangent(reference->b==node.id ? 1.f : 0.f);
        const float heading=node.hasHeading ? node.heading : Degrees(std::atan2(tangent.y,tangent.x));
        const Vec3 axis{std::cos(Radians(heading)),std::sin(Radians(heading)),0};
        float slopes[2]{},lengths[2]{},roll=0;
        for(int i=0;i<2;++i) {
            const auto* s=before.FindSegment(around[i]);const auto* other=before.FindNode(s->a==node.id ? s->b : s->a);
            const auto delta=other->position-node.position;
            lengths[i]=std::max(.1f,Length(Horizontal(delta)));
            slopes[i]=(elevation(*other)-elevation(node))/lengths[i]*(Dot(delta,axis)>=0 ? 1.f : -1.f);
            const auto d=before.CurveOf(*s).Tangent(.5f);
            roll+=before.BankAt(*s,.5f)*(Dot(d,axis)>=0 ? 1.f : -1.f)*.5f;
        }
        // A monotone cubic tangent avoids introducing a hump at a crest/valley.
        const float slope=slopes[0]*slopes[1]<=0 ? 0.f :
            (lengths[0]+lengths[1])/(lengths[0]/slopes[0]+lengths[1]/slopes[1]);
        targets.push_back({node.id,heading,Degrees(std::atan(slope)),roll,elevation(node)});
    }
    for(const auto& t:targets) {
        auto* node=FindNode(t.id);
        if(height)node->position.z=t.z;
        if(grade){
            // Pin the existing plan-view handles before setting a shared pitch
            // frame, including mixed manual/automatic handle directions.
            if(!node->hasHeading)for(auto id:before.SegmentsAt(t.id)) {
                auto* s=FindSegment(id);const auto curve=before.CurveOf(*before.FindSegment(id));
                const auto d=s->a==t.id ? curve.p1-curve.p0 : curve.p2-curve.p3;
                auto& direction=s->a==t.id ? s->directionA : s->directionB;
                if(!direction)direction=Degrees(std::atan2(d.y,d.x));
            }
            node->hasHeading=true;node->heading=t.heading;SetNodePitch(t.id,t.pitch);
        }
        if(bank)SetNodeBank(t.id,t.bank,t.heading);
    }
    if(!targets.empty())SetDirty();return targets.size();
}

std::optional<float> Network::NodeBankAt(const Segment& segment, u32 id) const {
    const auto* node=FindNode(id);
    if (!node || !node->bank) return {};
    const float yaw=Radians(node->hasHeading ? node->heading : node->bankHeading);
    const auto tangent=CurveOf(segment).Tangent(segment.a==id ? 0.f : 1.f);
    return *node->bank*(Dot(tangent,Vec3{std::cos(yaw),std::sin(yaw),0})>=0 ? 1.f : -1.f);
}

float Network::BankAt(const Segment& segment, float t) const {
    const auto curve=CurveOf(segment);
    auto stations=Stations(curve,0.f,1.f);
    if (stations.size()<2) return 0.f;
    ApplyBanking(segment.profile,curve,stations,EaseBankAt(segment,segment.a),EaseBankAt(segment,segment.b),
                 NodeBankAt(segment,segment.a),NodeBankAt(segment,segment.b));
    return Degrees(StationBankAt(stations,std::clamp(t,0.f,1.f)));
}

bool Network::EaseBankAt(const Segment& segment, u32 node) const {
    const auto around=SegmentsAt(node);
    if (around.size()==1 && segment.profile.bankMode==2 && !FindGameJunction(node) &&
        std::none_of(faceJunctions_.begin(),faceJunctions_.end(),[&](const auto& j){return j.node==node;}))
        return false; // An explicitly banked open end must show its set angle.
    if (around.size()!=2) return true;
    const auto* other=FindSegment(around[0]==segment.id ? around[1] : around[0]);
    return !other || other->profile.bankMode==0;
}

void Network::SetStraight(Segment& segment) {
    const auto* a=FindNode(segment.a);
    const auto* b=FindNode(segment.b);
    if (!a || !b) return;
    const Vec3 chord=b->position-a->position;
    const float heading=Degrees(std::atan2(chord.y,chord.x));
    segment.directionA=heading;
    segment.directionB=std::remainder(heading+180.f,360.f);
    segment.handleA=segment.handleB=std::hypot(chord.x,chord.y)/3.f;
    segment.liftSetA=segment.liftSetB=true;
    segment.liftA=chord.z/3.f;
    segment.liftB=-segment.liftA;
    SetDirty();
}

Curve Network::CurveOf(const Segment& segment) const {
    const Node* a = FindNode(segment.a);
    const Node* b = FindNode(segment.b);
    Curve curve;
    if (!a || !b) return curve;

    // The direction a segment leaves `node` in, towards `other`.
    auto leaving = [&](const Node& node, const Node& other) {
        const Vec3 chord = HorizontalDirection(other.position - node.position);
        if (node.hasHeading) {
            const Vec3 h{ std::cos(Radians(node.heading)), std::sin(Radians(node.heading)), 0.0f };
            return Dot(h, chord) >= 0.0f ? h : h * -1.0f;
        }
        const std::vector<u32> around = SegmentsAt(node.id);
        if (around.size() == 2) {
            // Smooth through the node: the direction from the far end of the
            // other segment to the far end of this one.
            const Segment* otherSegment = FindSegment(around[0] == segment.id ? around[1] : around[0]);
            const Node* behind = otherSegment
                ? FindNode(otherSegment->a == node.id ? otherSegment->b : otherSegment->a) : nullptr;
            if (behind) {
                const Vec3 through = HorizontalDirection(other.position - behind->position, chord);
                if (Dot(through, chord) > -0.2f) return through;
            }
        }
        return chord;
    };

    const auto direction = [&](const std::optional<float>& heading, const Node& from, const Node& to) {
        if (!heading) return leaving(from, to);
        const float angle = Radians(*heading);
        return Vec3{std::cos(angle), std::sin(angle), 0.0f};
    };
    const Vec3 da = direction(segment.directionA, *a, *b);
    const Vec3 db = direction(segment.directionB, *b, *a);
    const float span = Length(Horizontal(b->position - a->position));
    const float handle = span / 3.0f;
    const float handleA = segment.handleA > 0.0f ? segment.handleA : handle;
    const float handleB = segment.handleB > 0.0f ? segment.handleB : handle;
    const float rise = b->position.z - a->position.z;

    curve.p0 = a->position;
    curve.p3 = b->position;
    curve.p1 = a->position + da * handleA + Vec3{ 0.0f, 0.0f, segment.liftSetA ? segment.liftA : rise / 3.0f };
    curve.p2 = b->position + db * handleB + Vec3{ 0.0f, 0.0f, segment.liftSetB ? segment.liftB : -rise / 3.0f };
    const auto pitchLift = [&](const Node& node, Vec3 direction, float reach) {
        const float heading = Radians(node.heading);
        const Vec3 forward{std::cos(heading),std::sin(heading),0};
        return std::tan(Radians(node.pitch)) * reach * (Dot(direction,forward) >= 0 ? 1.f : -1.f);
    };
    if (a->hasPitch && !segment.liftSetA) curve.p1.z = a->position.z + pitchLift(*a,da,handleA);
    if (b->hasPitch && !segment.liftSetB) curve.p2.z = b->position.z + pitchLift(*b,db,handleB);
    curve.p0 = curve.p0 + segment.branchAnchor[0];
    curve.p1 = curve.p1 + segment.branchAnchor[0];
    curve.p2 = curve.p2 + segment.branchAnchor[1];
    curve.p3 = curve.p3 + segment.branchAnchor[1];
    return curve;
}

std::vector<TrafficLane> Network::TrafficLanes(bool race) const {
    std::vector<TrafficLane> lanes;
    for (const Segment& segment : segments_) {
        const auto profile = segment.MeshProfile();
        if (!(race ? segment.raceTraffic : profile.traffic)) continue;
        const Curve curve = CurveOf(segment);
        auto stations = Stations(curve, 0.0f, 1.0f);
        if (stations.size() < 2) continue;
        ApplyBanking(profile,curve,stations,EaseBankAt(segment,segment.a),EaseBankAt(segment,segment.b),
                     NodeBankAt(segment,segment.a),NodeBankAt(segment,segment.b));
        for (int i = 0; i < profile.Lanes(); ++i) {
            const bool forward = i >= segment.MaxBackward();
            auto& lane = lanes.emplace_back();
            lane = {segment.id, forward ? segment.a : segment.b, forward ? segment.b : segment.a, i, {}};
            lane.points.reserve(stations.size());
            for (const Station& station : stations) {
                float lateral=segment.LaneCentreAt(i,station.t);
                if(segment.shiftB && (segment.LaneSlotWidthAt(i,0)<.01f || segment.LaneSlotWidthAt(i,1)<.01f)) {
                    // The line of a disappearing auxiliary lane joins the centre
                    // of its neighbour; ending on the road edge strands traffic.
                    const float w=segment.LaneWidthAt(station.t);
                    lateral+=(forward ? -1.f : 1.f)*.5f*(w-segment.LaneSlotWidthAt(i,station.t));
                }
                lane.points.push_back(station.At(segment.ShiftAt(station.t)+lateral,0.0f));
            }
            if (!forward) std::reverse(lane.points.begin(), lane.points.end());
        }
    }
    return lanes;
}

bool Network::NearestOnSegment(const Segment& segment, const Vec3& point, float& t, float& distance) const {
    const Curve curve = CurveOf(segment);
    distance = 1e30f;
    const int steps = 128;
    for (int i = 0; i <= steps; ++i) {
        const float ti = (float)i / steps;
        const float d = Length(Horizontal(curve.At(ti) - point));
        if (d < distance) { distance = d; t = ti; }
    }
    // Refine around the best sample.
    float lo = std::max(0.0f, t - 1.0f / steps), hi = std::min(1.0f, t + 1.0f / steps);
    for (int k = 0; k < 20; ++k) {
        const float m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
        const float d1 = Length(Horizontal(curve.At(m1) - point));
        const float d2 = Length(Horizontal(curve.At(m2) - point));
        if (d1 < d2) hi = m2; else lo = m1;
    }
    t = (lo + hi) * 0.5f;
    distance = Length(Horizontal(curve.At(t) - point));
    return true;
}

// ---------------------------------------------------------------------------

std::vector<MeshPiece> Network::BuildMesh(std::vector<Pole>* polesOut, std::map<u32, std::vector<RoadFrame>>* frames) const {
    std::vector<MeshPiece> pieces;
    std::vector<Pole> poles;

    // Median endpoint sections in world space, including asymmetric lanes,
    // width overrides and banking. A cap is omitted only for a matching solid.
    const auto medianSection=[&](const Segment& s,u32 node) {
        const float t=s.b==node ? 1.f : 0.f;
        const auto profile=s.MeshProfile();const auto curve=CurveOf(s);
        const auto forward=HorizontalDirection(curve.Tangent(t));
        Station station;station.point=curve.At(t);station.right=RightOf(forward);station.bank=Radians(BankAt(s,t));
        const float width=s.MedianAt(t);
        const float centre=s.ShiftAt(t)-s.WidthAt(t)*.5f+s.Backward(t>0)*s.LaneWidthAt(t)+width*.5f;
        const float top=profile.medianType==4 ? std::min(.3f,width*.5f) : width;
        const float h=profile.medianType==4 ? std::max(.3f,profile.medianHeight) : profile.medianHeight;
        return std::array<Vec3,4>{station.At(centre-width*.5f,0),station.At(centre+width*.5f,0),
            station.At(centre-top*.5f,h),station.At(centre+top*.5f,h)};
    };
    const auto medianContinues=[&](const Segment& s,u32 node) {
        const auto around=SegmentsAt(node);if(around.size()!=2)return false;
        const auto* other=FindSegment(around[0]==s.id ? around[1] : around[0]);
        if(!other||other->routeOnly||other->MeshProfile().medianType<2||
            (s.MeshProfile().medianType==4)!=(other->MeshProfile().medianType==4)||
            other->MedianAt(other->b==node ? 1.f : 0.f)<.01f)return false;
        const auto a=medianSection(s,node),b=medianSection(*other,node);
        const bool flip=Dot(CurveOf(s).Tangent(s.b==node ? 1.f : 0.f),CurveOf(*other).Tangent(other->b==node ? 1.f : 0.f))<0;
        for(size_t i=0;i<4;++i)if(Length(a[i]-b[flip ? (i^1) : i])>.02f)return false;
        return true;
    };

    // Follow complete painted chains, not individual segment origins. Reverse
    // U and V together for oppositely authored spans. Closed loops distribute
    // a small repeat adjustment instead of leaving one unavoidable phase seam.
    std::map<u32,MedianPaintFrame> medianPaint;
    std::map<u32,std::vector<u32>> paintAt;
    std::map<u32,float> paintLengths;
    for(const auto& s:segments_)if(!s.routeOnly&&s.MeshProfile().medianType==1&&s.MeshProfile().MedianWidth()>.01f) {
        paintAt[s.a].push_back(s.id);paintAt[s.b].push_back(s.id);
        const auto stations=Stations(CurveOf(s),0,1);paintLengths[s.id]=stations.empty() ? 0 : stations.back().distance;
    }
    const auto nextPaint=[&](u32 node,u32 from)->u32 {
        const auto it=paintAt.find(node);if(it==paintAt.end()||it->second.size()!=2||SegmentsAt(node).size()!=2)return 0;
        const auto id=it->second[0]==from ? it->second[1] : it->second[0];
        const auto* a=FindSegment(from);const auto* b=FindSegment(id);
        if(a->MeshProfile().MedianTexture()!=b->MeshProfile().MedianTexture())return 0;
        const auto sa=medianSection(*a,node),sb=medianSection(*b,node);
        if(Length((sa[0]+sa[1]-sb[0]-sb[1])*.5f)>.02f)return 0;
        return id;
    };
    const auto paintChain=[&](u32 start,u32 first) {
        std::vector<std::pair<u32,bool>> chain;std::set<u32> seen;u32 node=start,id=first;float cycles=0;bool loop=false;
        while(id&&!medianPaint.count(id)&&seen.insert(id).second) {
            const auto* s=FindSegment(id);const bool forward=s->a==node;chain.push_back({id,forward});
            cycles+=paintLengths[id]/std::max(.5f,s->profile.textureLength);
            node=forward ? s->b : s->a;id=nextPaint(node,id);
            if(id==first&&node==start){loop=true;break;}
        }
        const float factor=loop&&cycles>.0001f ? std::max(1.f,std::round(cycles))/cycles : 1.f;
        float phase=0;
        for(const auto& [road,forward]:chain) {
            const float rate=factor/std::max(.5f,FindSegment(road)->profile.textureLength);
            const float span=paintLengths[road]*rate;
            medianPaint[road]={phase+(forward ? 0.f : span),forward ? rate : -rate};phase+=span;
        }
    };
    for(const auto& [road,length]:paintLengths)if(!medianPaint.count(road)) {
        const auto* s=FindSegment(road);
        if(!nextPaint(s->a,road))paintChain(s->a,road);
        else if(!nextPaint(s->b,road))paintChain(s->b,road);
    }
    for(const auto& [road,length]:paintLengths)if(!medianPaint.count(road))paintChain(FindSegment(road)->a,road);

    // ---- junctions: how far each road is pulled back from its node --------
    std::map<u32, Trim> trims;
    std::map<u32, std::vector<JunctionEnd>> junctions;
    std::set<u32> laneForks;
    std::map<u32,std::set<u32>> adjoining;
    for (const Node& node : nodes_) {
        auto ends = JunctionEnds(*this, node);
        if (ends.empty()) continue;
        if (HighwayJunction(node.id) && std::any_of(ends.begin(),ends.end(),[&](const JunctionEnd& e) {
                return FindSegment(e.segment)->ArmAt(node.id) == BranchArm::Approach;
            })) {
            laneForks.insert(node.id);
            std::vector<std::vector<u32>> arms;
            for (const auto& end : ends) {
                const auto& s = *FindSegment(end.segment);
                if (s.ArmAt(node.id) == BranchArm::Approach) continue;
                arms.push_back({s.id});
                const u32 mouth = s.a == node.id ? s.b : s.a;
                if (FindNode(mouth)->branchMouth)
                    for (u32 extension : SegmentsAt(mouth)) if (extension != s.id) arms.back().push_back(extension);
            }
            for (const auto& arm : arms) for (u32 id : arm)
                for (const auto& other : arms) if (&arm != &other)
                    adjoining[id].insert(other.begin(),other.end());
            junctions[node.id] = std::move(ends);
            continue;
        }
        for (const auto& end : ends) {
            Trim& trim = trims[end.segment];
            if (end.atStart) trim.startT = end.trimT;
            else trim.endT = end.trimT;
        }
        junctions[node.id] = std::move(ends);
    }

    const auto jointWidth = [&](u32 id) {
        const Node* node=FindNode(id);
        return node && node->expansionJoint ? (SegmentsAt(id).size()==2 ? .18f : .36f) : 0.f;
    };
    // The renderer, fork noses and collision all use these same cross-sections.
    std::map<u32,std::vector<Station>> sections;
    for (const Segment& s : segments_) {
        if (s.routeOnly) continue;
        const Trim trim = trims.count(s.id) ? trims.at(s.id) : Trim{};
        if (trim.endT-trim.startT < .01f) continue;
        const auto curve=CurveOf(s);
        auto& rows=sections[s.id];
        rows=Stations(curve,trim.startT,trim.endT,jointWidth(s.a),jointWidth(s.b));
        CrossSections(s,s.MeshProfile(),rows);
        ApplyBanking(s.profile,curve,rows,EaseBankAt(s,s.a),EaseBankAt(s,s.b),
                     NodeBankAt(s,s.a),NodeBankAt(s,s.b));
        for (auto& row : rows) row.point=row.At(s.ShiftAt(row.t),0);
    }
    // Connected profiles share one physical cross-section at a two-arm join.
    std::set<std::pair<u32,u32>> sharedRampEnds;
    for (const auto& node : nodes_) {
        const auto ids=SegmentsAt(node.id);
        if (ids.size()!=2 || !sections.count(ids[0]) || !sections.count(ids[1])) continue;
        const Segment* roads[]={FindSegment(ids[0]),FindSegment(ids[1])};
        const bool atB[]={roads[0]->b==node.id,roads[1]->b==node.id};
        const float sign=atB[0]==atB[1] ? -1.f : 1.f;
        const auto single=[&](int i){return roads[i]->Forward(atB[i])+roads[i]->Backward(atB[i])==1;};
        const bool rampJoin = single(0) && single(1);
        if (!rampJoin) {
            const auto lanes = [&](int i, bool forward) {
                return forward ? roads[i]->Forward(atB[i]) : roads[i]->Backward(atB[i]);
            };
            // Mixed profiles need a connector, not an overlap between incompatible strips.
            if (lanes(0, true) != lanes(1, sign > 0) ||
                lanes(0, false) != lanes(1, sign < 0)) continue;
            if (jointWidth(node.id) > 0) continue;
        }
        const auto endpoint=[&](int i) {const auto& r=sections.at(ids[i]);return atB[i] ? r.back() : r.front();};
        const Station ends[]={endpoint(0),endpoint(1)};
        if (Dot(ends[0].right,ends[1].right*sign)<.1f) continue;
        const auto centre=(ends[0].point+ends[1].point)*.5f;
        const auto right=Normalize(ends[0].right+ends[1].right*sign);
        const float bank=(ends[0].bank+sign*ends[1].bank)*.5f;
        const float width=(roads[0]->WidthAt(ends[0].t)+roads[1]->WidthAt(ends[1].t))*.5f;
        const float walk=(roads[0]->WalkAt(ends[0].t)+roads[1]->WalkAt(ends[1].t))*.5f;
        for (int i=0;i<2;++i) {
            auto& rows=sections.at(ids[i]);
            const auto& road=*roads[i];const float orientation=i ? sign : 1.f;
            const float reach=std::min(rows.back().distance*.45f,std::max(6.f,width*2));
            if (reach<.001f) continue;
            if (rampJoin) sharedRampEnds.emplace(road.id,node.id);
            for (auto& row : rows) {
                const float from=atB[i] ? rows.back().distance-row.distance : row.distance;
                if (from>=reach) continue;
                float w=1-from/reach;w=w*w*(3-2*w);
                row.point=row.point+(centre-ends[i].point)*w;
                row.right=HorizontalDirection(row.right+(right*orientation-ends[i].right)*w,row.right);
                row.forward={-row.right.y,row.right.x,0};
                row.bank+=(bank*orientation-ends[i].bank)*w;
                if (roads[0]->profile.bridge && roads[1]->profile.bridge) {
                    row.deckBevel+=w*((ends[0].deckBevel+ends[1].deckBevel)*.5f-ends[i].deckBevel);
                    row.deckDepth+=w*((ends[0].deckDepth+ends[1].deckDepth)*.5f-ends[i].deckDepth);
                }
                const float factor=1+w*(width/std::max(.001f,road.WidthAt(ends[i].t))-1);
                for (int k=0;k<row.sectionPoints;++k) row.sectionTo[k]*=factor;
                row.widthScale*=factor;
                if (road.profile.sidewalkWidth>.0001f)
                    row.walkScale+=w*(walk-road.WalkAt(ends[i].t))/road.profile.sidewalkWidth;
            }
        }
    }

    RampTexturePhase(*this,sections,sharedRampEnds);
    if (frames) {
        for (const auto& [id, rows] : sections) {
            const auto& profile = FindSegment(id)->MeshProfile();
            auto& result = (*frames)[id];
            for (const auto& row : rows) {
                const float half = profile.HalfRoad();
                const float extent = row.Across(half + profile.sidewalkWidth, half);
                result.push_back({row.point, row.right, extent, row.bank});
            }
        }
    }

    // Test each shoulder against the neighbouring arms of the same fork. Use the
    // very same open intervals for kerbs, guardrails, their collision and props.
    struct ShoulderSpan { Vec3 a, b; float halfA, halfB; };
    std::map<u32,std::vector<ShoulderSpan>> footprints;
    for (const auto& [id, neighbours] : adjoining) {
        const auto& road = *FindSegment(id);
        if (!sections.count(id)) continue;
        const auto& rows=sections.at(id);
        for (size_t i=1; i<rows.size(); ++i) {
            const auto radius = [&](float t) { return road.WidthAt(t)*.5f + road.WalkAt(t) + road.profile.wallThickness*.5f; };
            footprints[id].push_back({rows[i-1].point,rows[i].point,radius(rows[i-1].t),radius(rows[i].t)});
        }
    }
    const auto occupied = [&](u32 id, Vec3 point) {
        const auto entry = adjoining.find(id);
        if (entry == adjoining.end()) return false;
        for (u32 other : entry->second) if (footprints.count(other)) for (const auto& span : footprints.at(other)) {
            const Vec3 line = Horizontal(span.b-span.a);
            const float t = Dot(Horizontal(point-span.a),line) / std::max(.00001f,Dot(line,line));
            if (t < -.02f || t > 1.02f) continue;
            const auto delta = point - (span.a+(span.b-span.a)*t);
            if (std::fabs(delta.z)<2.5f && Length(Horizontal(delta))<=span.halfA+(span.halfB-span.halfA)*t+.25f)
                return true;
        }
        return false;
    };

    for (u32 hub:laneForks) {
        const Segment* through=nullptr;
        for (const auto& end:junctions.at(hub)) {
            const auto* arm=FindSegment(end.segment);
            if (arm->ArmAt(hub)==BranchArm::Through) through=arm;
        }
        if (!through) continue;
        for (const auto& end:junctions.at(hub)) {
            const auto* arm=FindSegment(end.segment);
            if (arm->ArmAt(hub)==BranchArm::Ramp || arm->ArmAt(hub)==BranchArm::MergeRamp)
                BuildForkGore(*this,sections,hub,*through,*arm,w2cJunctions_,pieces);
        }
    }
    for (const auto& entry:adjoining) {
        const auto id=entry.first;
        if (!sections.count(id)) continue;
        auto& rows=sections.at(id);
        const auto& road=*FindSegment(id);
        for (size_t i=0;i+1<rows.size();++i) for(int side:{-1,1}) {
            const auto edge=[&](const Station& st) {
                return st.At(side*(road.WidthAt(st.t)*.5f+road.WalkAt(st.t)*.5f),0);
            };
            const auto a=edge(rows[i]), b=edge(rows[i+1]);
            if (occupied(id,a) || occupied(id,(a+b)*.5f) || occupied(id,b))
                rows[i].openSides |= side<0 ? 1 : 2;
        }
    }
    // ---- segments ----------------------------------------------------------
    for (const Segment& s : segments_) {
        if (s.routeOnly) continue;
        auto meshSegment=s;meshSegment.profile=s.MeshProfile();
        const auto& meshProfile=meshSegment.profile;
        const Curve curve = CurveOf(s);
        const Trim trim = trims.count(s.id) ? trims[s.id] : Trim{};
        if (trim.endT - trim.startT < 0.01f) continue;
        const float jointStart=jointWidth(s.a), jointEnd=jointWidth(s.b);
        const auto& stations=sections.at(s.id);
        if (stations.size()<2) continue;
        // The junction ends take their banked cross-section from here.
        for (auto& [nodeId, ends] : junctions)
            for (JunctionEnd& end : ends)
                if (end.segment == s.id) {
                    end.station = end.atStart ? stations.front() : stations.back();
                    end.hasStation = true;
                }

        for(bool end:{false,true}) {
            const auto nodeId=end ? s.b : s.a;
            if(!junctions.count(nodeId))continue;
            auto node=*FindNode(nodeId);
            node.crosswalks=s.approachCrosswalk[end].value_or(node.crosswalks);
            node.stopLine=s.approachStopLine[end].value_or(node.stopLine);
            if(!node.crosswalks && !node.stopLine && !node.turnArrows && !node.signalMode && !node.dividerStyle)continue;
            MeshPiece paint; paint.name="JUNCTION_PAINT_"+std::to_string(nodeId)+"_"+std::to_string(s.id);
            paint.segment=s.id;
            JunctionApproach(node,s,end,stations,AvailableTurns(nodeId,s),w2cJunctions_,furniture_,paint,poles);
            if(paint.VertexCount())pieces.push_back(std::move(paint));
        }
        const float total = stations.back().distance;
        MedianPaintFrame paint{0,1.f/std::max(.5f,s.profile.textureLength)};
        if(const auto it=medianPaint.find(s.id);it!=medianPaint.end()) {
            paint=it->second;
            if(trim.startT>0){const auto prefix=Stations(curve,0,trim.startT);if(!prefix.empty())paint.offset+=prefix.back().distance*paint.scale;}
        }
        const size_t polesBefore = poles.size();
        PlacePoles(meshSegment, stations, poles);
        const auto removeInnerProps = [&](size_t start) {
            if (adjoining.count(s.id)) poles.erase(std::remove_if(poles.begin()+start,poles.end(),
                [&](const Pole& p){return occupied(s.id,p.position);}), poles.end());
        };
        removeInnerProps(polesBefore);
        const auto centreBegin=poles.size();
        PlaceCentrePosts(meshSegment,stations,poles);
        if(furniture_) for(size_t i=polesBefore;i<poles.size();++i) furniture_(poles[i],i<centreBegin);
        // A pole is solid: a post of collision round each, which the game's
        // own model does not bring when it is placed.
        {
            MeshPiece posts;
            char postsName[64];
            std::snprintf(postsName, sizeof(postsName), "ROAD_L%u", s.id);
            posts.name = postsName;
            posts.segment = s.id;
            for (size_t k = polesBefore; k < poles.size(); ++k) {
                if(poles[k].movable)continue;
                const Vec3 c = poles[k].position;
                const float w = 0.25f;
                CollisionWall post;
                post.barrier = false;
                post.height = 6.0f;
                post.surface = kSurfaceWall;
                post.points = { { c.x - w, c.y - w, c.z }, { c.x + w, c.y - w, c.z }, { c.x + w, c.y + w, c.z },
                                { c.x - w, c.y + w, c.z }, { c.x - w, c.y - w, c.z } };
                posts.walls.push_back(std::move(post));
            }
            if (!posts.walls.empty()) pieces.push_back(std::move(posts));
        }
        PlaceTunnelLights(meshSegment,stations,poles);
        const auto firstWallModel = poles.size();
        PlaceWallModels(meshSegment, stations, poles);
        removeInnerProps(firstWallModel);
        // Crossings at the ends that meet a junction which asks for them.
        const auto crosses = [&](u32 nodeId) {
            if (const GameJunction* gj = FindGameJunction(nodeId)) return gj->crosswalks;   // across the mouth
            return false;
        };
        const float reach = std::min(kCrosswalkDepth, total * 0.4f);
        const float crossBefore = crosses(s.a) ? reach : -1.0f;
        const float crossAfter = crosses(s.b) ? total - reach : total + 1.0f;
        // The median opens out over the last stretch before a junction.
        const float open = std::min(kCrosswalkDepth + 6.0f, total * 0.4f);
        const float medianBefore = (junctions.count(s.a) && !laneForks.count(s.a)) ? open : -1.0f;
        const float medianAfter = (junctions.count(s.b) && !laneForks.count(s.b)) ? total - open : total + 1.0f;
        // Where it meets a road with fewer lanes at a through node, its
        // extra lanes taper away towards that node.
        StretchTaper taper;
        taper.total = total;
        for(int end=0;end<2;++end) {
            const u32 id=end ? s.b : s.a;
            if(junctions.count(id)) {
                const auto& node=*FindNode(id);
                if(node.dividerStyle)taper.customDividers[end]=std::min(total*.49f,(node.crosswalks ? 3.5f : 0.f)+node.stopSetback+17.f);
            }
        }
        taper.length = std::min(std::max(5.0f, s.profile.taperLength), total * 0.9f);
        for (int end = 0; end < 2; ++end) {
            if (sharedRampEnds.count({s.id,end ? s.b : s.a})) continue;
            if(end ? (s.forwardB||s.backwardB) : (s.forwardA||s.backwardA))continue;
            const u32 nodeId = end ? s.b : s.a;
            const std::vector<u32> around = SegmentsAt(nodeId);
            if (around.size() != 2) continue;
            const Segment* o = FindSegment(around[0] == s.id ? around[1] : around[0]);
            if (!o || o->id == s.id || o->routeOnly) continue;
            // The other road's lanes in this road's direction of travel.
            const bool sameWay = (s.a == nodeId) != (o->a == nodeId);
            const int oForward = sameWay ? o->profile.lanesForward : o->profile.lanesBackward;
            const int oBackward = sameWay ? o->profile.lanesBackward : o->profile.lanesForward;
            taper.lanes[end][1] = std::max(0, s.profile.lanesForward - oForward);
            taper.lanes[end][0] = std::max(0, s.profile.lanesBackward - oBackward);
            // Its left edge there, once tapered, against the other road's
            // (both across this road's way): the difference slides away
            // over the taper.
            const float ownHalf = s.WidthAt(float(end)) * 0.5f;
            const float ownShift = s.ShiftAt(float(end));
            const float otherShift = o->ShiftAt(o->b == nodeId ? 1.f : 0.f) * (sameWay ? 1.f : -1.f);
            const float ownLeft = -ownHalf + ownShift +
                taper.lanes[end][0] * s.profile.laneWidth * ownHalf / s.profile.HalfRoad();
            const float otherHalf = o->WidthAt(o->a == nodeId ? 0.0f : 1.0f) * 0.5f;
            const float otherLeft = -otherHalf + otherShift;
            if (taper.lanes[end][0] || taper.lanes[end][1] || std::fabs(ownShift - otherShift) > 1e-3f)
                taper.slide[end] = otherLeft - ownLeft;
        }
        // Split off at the same node as another road (an exit and the lanes
        // going on): the walls between them start where they have parted.
        for (int end = 0; end < 2; ++end) {
            const Node* here = FindNode(end ? s.b : s.a);
            if (!here || !here->follow) continue;
            std::vector<const Segment*> siblings;
            for (const Node& other : nodes_)
                if (other.follow == here->follow && other.id != here->id)
                    for (u32 id : SegmentsAt(other.id))
                        if (const Segment* o = FindSegment(id)) siblings.push_back(o);
            if (siblings.empty()) continue;
            for (int side = -1; side <= 1; side += 2) {
                if (!s.profile.Wall(side)) continue;
                float skip = 0.0f;
                for (size_t k = 0; k < stations.size(); ++k) {
                    const Station& st = stations[end ? stations.size() - 1 - k : k];
                    const float from = end ? total - st.distance : st.distance;
                    if (from > 200.0f) break;
                    const Vec3 wallAt = st.At(st.Across(s.profile.Edge(side) * side, s.profile.HalfRoad()), 0.0f);
                    float gap = 1e30f;
                    for (const Segment* o : siblings) {
                        float t = 0.0f, distance = 0.0f;
                        NearestOnSegment(*o, wallAt, t, distance);
                        const Curve oc = CurveOf(*o);
                        const Vec3 q = oc.At(t);
                        const Vec3 right = RightOf(HorizontalDirection(oc.Tangent(t)));
                        const int facing = Dot(Horizontal(wallAt - q), right) >= 0.0f ? 1 : -1;
                        const float edge = o->WidthAt(t) * 0.5f + (o->profile.Walk(facing) ? o->profile.sidewalkWidth : 0.0f);
                        gap = std::min(gap, distance - edge - std::fabs(o->ShiftAt(t)));
                    }
                    if (gap >= 0.5f) break;
                    skip = from + 0.01f;
                }
                if (skip > 0.0f) taper.wallSkip[end][side > 0 ? 1 : 0] = std::min(skip, total);
            }
        }
        if(s.profile.wallThickness>0) for(int end:{0,1}) {
            const auto node=end ? s.b : s.a;
            const auto neighbours=SegmentsAt(node);
            if(neighbours.size()!=2)continue;
            const auto* next=FindSegment(neighbours[0]==s.id ? neighbours[1] : neighbours[0]);
            if(!next)continue;
            for(int side:{-1,1}) {
                const int adjacentSide=(end==(next->b==node)) ? -side : side;
                const auto& other=next->profile;
                taper.wallEnd[end][side>0]=next->routeOnly || (!other.tunnelStyle && !other.Wall(adjacentSide)) ||
                    other.wallStyle!=0 || other.wallThickness<s.profile.wallThickness-.001f ||
                    (other.tunnelStyle==0)!=(s.profile.tunnelStyle==0);
            }
        }
        const bool medianCapA=!medianContinues(s,s.a),medianCapB=!medianContinues(s,s.b);
        const int count = std::max(1, (int)std::ceil(total / kPieceLength));
        size_t first = 0;
        for (int k = 0; k < count; ++k) {
            const float until = total * (float)(k + 1) / count;
            size_t last = first;
            while (last + 1 < stations.size() && (stations[last].distance < until - 1e-3f || last == first)) ++last;
            if (k == count - 1) last = stations.size() - 1;
            if (last <= first) break;
            MeshPiece piece;
            char name[64];
            std::snprintf(name, sizeof(name), "ROAD_S%u_%d", s.id, k);
            piece.name = name;
            piece.segment = s.id;

            for (size_t start=first; start<last;) {
                const int mask=stations[start].openSides;
                size_t stop=start+1;
                while (stop<last && stations[stop].openSides==mask) ++stop;
                RoadProfile section=meshProfile;
                if (mask&1) section.wallLeft=section.sidewalkLeft=false;
                if (mask&2) section.wallRight=section.sidewalkRight=false;
                BuildStretch(section, stations, start, stop, crossBefore, crossAfter, medianBefore, medianAfter, piece,
                         taper,
                         start == 0 && SegmentsAt(s.a).size() == 1 && !FindGameJunction(s.a) &&
                             std::none_of(faceJunctions_.begin(), faceJunctions_.end(), [&](const auto& j) { return j.node == s.a; }),
                         stop + 1 == stations.size() && SegmentsAt(s.b).size() == 1 && !FindGameJunction(s.b) &&
                             std::none_of(faceJunctions_.begin(), faceJunctions_.end(), [&](const auto& j) { return j.node == s.b; }),
                         medianCapA,medianCapB,paint,jointStart,jointEnd);
                start=stop;
            }
            pieces.push_back(std::move(piece));
            first = last;
        }
    }

    // ---- junctions made into the game's roads ---------------------------------
    for (const GameJunction& j : gameJunctions_) {
        float mouthHalf = 0.0f, branchWalk = 0.0f;
        MouthOf(j, mouthHalf, branchWalk);
        MeshPiece piece;
        char name[64];
        std::snprintf(name, sizeof(name), "ROAD_G%u", j.node);
        piece.name = name;
        piece.node = j.node;
        BuildGameJunction(j, mouthHalf, branchWalk, piece);
        pieces.push_back(std::move(piece));
    }

    // ---- junctions made of the game's faces ------------------------------------
    for (const FaceJunction& j : faceJunctions_) {
        MeshPiece piece;
        if (BuildFaceJunctionPiece(j, piece) && (piece.VertexCount() || !piece.walls.empty()))
            pieces.push_back(std::move(piece));
    }

    // ---- junction surfaces -------------------------------------------------
    for (auto& [nodeId, ends] : junctions) {
        if (laneForks.count(nodeId)) continue;
        const Node& node = *FindNode(nodeId);
        if (std::any_of(ends.begin(), ends.end(), [](const JunctionEnd& e) { return !e.hasStation; })) continue;
        MeshPiece piece;
        char name[64];
        std::snprintf(name, sizeof(name), "ROAD_J%u", nodeId);
        piece.name = name;
        piece.node = nodeId;

        const bool highway = HighwayJunction(nodeId);
        const auto buildRibbonJunction = [&](MeshPiece& ribbonPiece, bool retainDecks) {
            std::vector<std::vector<Vec3>> ribbons;
            std::vector<std::array<Vec3,2>> mouths;
            for(const auto& end:ends) {
                const auto& s=*FindSegment(end.segment);const auto p=s.MeshProfile();const auto curve=CurveOf(s);
                auto sections=Stations(curve,end.atStart ? 0.f : end.trimT,end.atStart ? end.trimT : 1.f);
                CrossSections(s,p,sections);ApplyBanking(p,curve,sections,EaseBankAt(s,s.a),EaseBankAt(s,s.b),NodeBankAt(s,s.a),NodeBankAt(s,s.b));
                for(auto& st:sections)st.point=st.At(s.ShiftAt(st.t),0);
                std::vector<Vec3> polygon;
                for(const auto& st:sections)polygon.push_back(st.At(-s.WidthAt(st.t)*.5f,0));
                for(auto it=sections.rbegin();it!=sections.rend();++it)polygon.push_back(it->At(s.WidthAt(it->t)*.5f,0));
                double area=0;for(size_t i=0;i<polygon.size();++i){const auto a=polygon[i],b=polygon[(i+1)%polygon.size()];area+=double(a.x)*b.y-double(a.y)*b.x;}
                if(area<0)std::reverse(polygon.begin(),polygon.end());ribbons.push_back(std::move(polygon));
                const auto& st=end.atStart ? sections.back() : sections.front();
                mouths.push_back({st.At(-s.WidthAt(st.t)*.5f,0),st.At(s.WidthAt(st.t)*.5f,0)});
            }
            const auto outline = RibbonUnion(ribbons);
            if (FillJunctionSurface(ribbonPiece, outline)) {
                const Vec3 up{0,0,1};
                const auto color=Grey(.5f);
                const auto onMouth=[&](Vec3 p,Vec3 q) {
                    for(const auto& mouth:mouths) {
                        const auto d=Horizontal(mouth[1]-mouth[0]);const float length=Length(d);if(length<.001f)continue;
                        const auto on=[&](Vec3 v){const auto r=Horizontal(v-mouth[0]);return std::abs(Cross(d,r).z)/length<.01f&&Dot(r,d)>=-.01f&&Dot(r,d)<=length*length+.01f;};
                        if(on(p)&&on(q))return true;
                    }return false;
                };
                std::vector<bool> openings(outline.size());for(size_t i=0;i<outline.size();++i)openings[i]=onMouth(outline[i],outline[(i+1)%outline.size()]);
                std::vector<Vec3> normals(outline.size());
                for(size_t i=0;i<outline.size();++i){const size_t previous=(i+outline.size()-1)%outline.size();
                    const auto a=RightOf(HorizontalDirection(outline[i]-outline[previous])),b=RightOf(HorizontalDirection(outline[(i+1)%outline.size()]-outline[i]));
                    if(openings[previous])normals[i]=b;else if(openings[i])normals[i]=a;
                    else {const auto n=HorizontalDirection(a+b,b);normals[i]=n*(1.f/std::max(.35f,Dot(n,b)));}
                }
                for(size_t i=0;i<outline.size();++i)if(!openings[i]) {
                    const size_t j=(i+1)%outline.size();const auto a=outline[i],b=outline[j],mid=(a+b)*.5f;
                    const Segment* road=nullptr;float best=1e30f,parameter=0;
                    for(const auto& end:ends){const auto* s=FindSegment(end.segment);float t=0,d=0;NearestOnSegment(*s,mid,t,d);const float edge=std::abs(d-s->WidthAt(t)*.5f);if(edge<best){best=edge;road=s;parameter=t;}}
                    if(!road)continue;const auto& p=road->profile;const auto c=CurveOf(*road);const auto right=RightOf(HorizontalDirection(c.Tangent(parameter)));
                    const int side=Dot(mid-c.At(parameter),right)>=0 ? 1 : -1;
                    const float walk=p.Walk(side) ? road->WalkAt(parameter) : 0.f,h=walk>.01f ? p.sidewalkHeight : 0.f;
                    const auto outerA=a+normals[i]*walk,outerB=b+normals[j]*walk;const Vec3 top{0,0,h};const auto inward=RightOf(HorizontalDirection(b-a))*-1.f;
                    const float length=Length(b-a),v1=length/std::max(.5f,p.textureLength);
                    if(walk>.01f){auto& g=ribbonPiece.Group(p.sidewalkTexture);
                        const Vec3 inner{0,0,p.WalkInnerHeight()};
                        AddQuad(g,Vertex(a+inner,up,0,0,color),Vertex(outerA+top,up,1,0,color),Vertex(outerB+top,up,1,v1,color),Vertex(b+inner,up,0,v1,color),up,p.sidewalkQuarterTurns);
                        if (!p.sideRoad) AddQuad(g,Vertex(a,inward,0,0,color),Vertex(a+top,inward,1,0,color),Vertex(b+top,inward,1,v1,color),Vertex(b,inward,0,v1,color),inward,p.sidewalkQuarterTurns);
                        CollisionStrip strip;strip.left={a+inner,b+inner};strip.right={outerA+top,outerB+top};strip.surface=p.sidewalkSurface;strip.namedSurface=p.sideRoad || p.sidewalkSurface!=kSurfaceSidewalk;ribbonPiece.strips.push_back(std::move(strip));
                        if(h>.02f)ribbonPiece.walls.push_back({{a,b},false,h,p.sidewalkSurface});
                    }
                    if(p.Wall(side)&&p.wallHeight>.01f) {
                        if(p.wallStyle!=0 || p.wallThickness==0)ribbonPiece.walls.push_back({{outerA+top,outerB+top},p.wallStyle!=3,p.wallStyle==3 ? p.wallHeight : 0.f,kSurfaceWall});
                        if(p.wallStyle==0||p.wallStyle==1){auto& g=ribbonPiece.Group(p.wallTexture);const Vec3 rise{0,0,p.wallHeight};
                            WallShell(g,ribbonPiece,{outerA+top,outerA+top+rise,outerB+top+rise,outerB+top},
                                      normals[i],normals[j],inward,p.wallStyle==0 ? p.wallThickness : 0.f,0,v1,color,
                                      p.wallQuarterTurns,openings[(i+outline.size()-1)%outline.size()],openings[j]);
                        }
                    }
                }
                return true;
            }
            if (!retainDecks) return false;
            // Coincident or folded arms may not have a single exterior loop.
            // Preserve the banked road strips without putting walls across them.
            for (const auto& ring : ribbons) {
                const size_t count = ring.size();
                for (size_t i = 1; i < count / 2; ++i)
                    FillJunctionSurface(ribbonPiece, {ring[i-1], ring[i], ring[count-1-i], ring[count-i]});
            }
            return !ribbonPiece.areas.empty();
        };
        if (highway && buildRibbonJunction(piece, false)) {
            piece.name = "ROAD_H" + std::to_string(nodeId);
            pieces.push_back(std::move(piece));
            continue;
        }

        // A branch can share the main road's tangent at the node, then bend
        // to either side. Stitch the actual trimmed mouths in perimeter order.
        for (JunctionEnd& end : ends) {
            const Vec3 radial = end.station.point - node.position;
            end.angle = std::atan2(radial.y, radial.x);
            const Curve curve = CurveOf(*FindSegment(end.segment));
            end.direction = HorizontalDirection(curve.Tangent(end.station.t) * (end.atStart ? 1.f : -1.f));
        }
        std::sort(ends.begin(), ends.end(), [](const JunctionEnd& a, const JunctionEnd& b) {
            return a.angle != b.angle ? a.angle < b.angle : a.segment < b.segment;
        });

        const u32 color = Grey(0.5f);   // lit afterwards (LightPieces)
        const Vec3 up{ 0.0f, 0.0f, 1.0f };

        // Each end's corners, left and right as seen leaving the junction.
        struct Corner {
            Vec3 left, right;
            float halfRoad;
            const RoadProfile* profile;
            float walkWidth=0;
            bool walkLeft, walkRight, wallLeft, wallRight;
        };
        std::vector<Corner> corners;
        for (const JunctionEnd& end : ends) {
            const Segment& s = *FindSegment(end.segment);
            const float half = s.WidthAt(end.station.t) * 0.5f;
            // The station's own right runs along the segment; leaving the
            // junction at its far end turns it round.
            Corner c;
            c.left = end.station.At(end.atStart ? -half : half,0);
            c.right = end.station.At(end.atStart ? half : -half,0);
            c.halfRoad = half;
            c.profile = &s.profile;
            c.walkWidth=s.WalkAt(end.station.t);
            c.walkLeft = c.walkWidth>.01f && (end.atStart ? s.profile.sidewalkLeft : s.profile.sidewalkRight);
            c.walkRight = c.walkWidth>.01f && (end.atStart ? s.profile.sidewalkRight : s.profile.sidewalkLeft);
            c.wallLeft = end.atStart ? s.profile.wallLeft : s.profile.wallRight;
            c.wallRight = end.atStart ? s.profile.wallRight : s.profile.wallLeft;
            corners.push_back(c);
        }

        // The outline, counter-clockwise: across each end, then the fillet to
        // the next one.
        std::vector<Vec3> outline;
        for (size_t i = 0; i < ends.size(); ++i) {
            const size_t j = (i + 1) % ends.size();
            const Corner& c0 = corners[i];
            const Corner& c1 = corners[j];
            outline.push_back(c0.right);
            outline.push_back(c0.left);

            // The fillet from this end's left corner to the next one's right.
            float s = 0.0f, u = 0.0f;
            Vec3 control = (c0.left + c1.right) * 0.5f;
            const bool crossed = CrossLines(c0.left, ends[i].direction, c1.right, ends[j].direction, s, u);
            // Nearly parallel mouths can intersect far beyond the junction.
            const float cornerSpan = Length(Horizontal(c1.right - c0.left));
            if (crossed && s < 0 && u < 0 && std::max(-s, -u) <= cornerSpan)
                control = c0.left + ends[i].direction * s;
            control.z = (c0.left.z + c1.right.z) * 0.5f;

            std::vector<Vec3> fillet;
            for (int k = 1; k < kFilletSteps; ++k)
                fillet.push_back(Quadratic(c0.left, control, c1.right, (float)k / kFilletSteps));
            outline.insert(outline.end(), fillet.begin(), fillet.end());

            // Sidewalk and wall round the corner.
            std::vector<Vec3> edge;
            edge.push_back(c0.left);
            edge.insert(edge.end(), fillet.begin(), fillet.end());
            edge.push_back(c1.right);
            const float walk = c0.walkLeft && c1.walkRight
                ? std::min(c0.walkWidth, c1.walkWidth) : 0.0f;
            const auto rise = [&](size_t k, bool inner) -> Vec3 {
                const float t = float(k) / float(edge.size()-1);
                const float a = inner ? c0.profile->WalkInnerHeight() : c0.profile->sidewalkHeight;
                const float b = inner ? c1.profile->WalkInnerHeight() : c1.profile->sidewalkHeight;
                return {0,0,walk > .01f ? a+(b-a)*t : 0.f};
            };
            std::vector<Vec3> outer = edge;
            std::vector<Vec3> outward(edge.size());
            for (size_t k = 0; k < edge.size(); ++k) {
                const Vec3 along = edge[std::min(k + 1, edge.size() - 1)] - edge[k > 0 ? k - 1 : 0];
                Vec3 n = RightOf(HorizontalDirection(along, ends[i].direction));
                if (k == 0) n = HorizontalDirection(c0.left - c0.right);
                else if (k + 1 == edge.size()) n = HorizontalDirection(c1.right - c1.left);
                outward[k] = n;
                outer[k] = edge[k] + n * walk;
            }
            float run = 0.0f;
            if (walk > 0.01f) {
                MeshGroup& g = piece.Group(c0.profile->sidewalkTexture);
                const float tile = c0.profile->textureLength;
                const float kerbU = std::clamp(std::max(rise(0,true).z,rise(edge.size()-1,true).z) / walk, 0.0f, 1.0f);
                for (size_t k = 0; k + 1 < edge.size(); ++k) {
                    const float step = Length(edge[k + 1] - edge[k]);
                    const float v0 = run / tile, v1 = (run + step) / tile;
                    const auto a = edge[k]+rise(k,true), b = outer[k]+rise(k,false);
                    const auto c = outer[k+1]+rise(k+1,false), d = edge[k+1]+rise(k+1,true);
                    AddQuad(g, Vertex(a, up, 0, v0, color), Vertex(b, up, 1, v0, color),
                            Vertex(c, up, 1, v1, color), Vertex(d, up, 0, v1, color), up, c0.profile->sidewalkQuarterTurns);
                    if (rise(k,true).z > 0.f || rise(k+1,true).z > 0.f) {
                        const Vec3 face = outward[k] * -1.0f;
                        AddQuad(g, Vertex(edge[k], face, 0, v0, color), Vertex(a, face, kerbU, v0, color),
                                Vertex(d, face, kerbU, v1, color), Vertex(edge[k+1], face, 0, v1, color), face, c0.profile->sidewalkQuarterTurns);
                    }
                    run += step;
                }
            }
            if (walk > 0.01f) {
                for (size_t k=0; k+1<edge.size(); ++k) {
                    const auto material = (2*k+1 < edge.size()-1 ? c0 : c1).profile->sidewalkSurface;
                    CollisionStrip strip;
                    strip.left = {edge[k]+rise(k,true), edge[k+1]+rise(k+1,true)};
                    strip.right = {outer[k]+rise(k,false), outer[k+1]+rise(k+1,false)};
                    strip.surface = material;
                    strip.namedSurface=c0.profile->sideRoad || c1.profile->sideRoad || material!=kSurfaceSidewalk;
                    piece.strips.push_back(std::move(strip));
                    const float lip = std::min(rise(k,true).z, rise(k+1,true).z);
                    if (lip > .02f) piece.walls.push_back({{edge[k],edge[k+1]},false,lip,material});
                }
            }
            if (c0.wallLeft && c1.wallRight) {
                const RoadProfile& p = *c0.profile;
                CollisionWall wall;
                for (size_t k=0;k<outer.size();++k) wall.points.push_back(outer[k]+rise(k,false));
                wall.barrier = p.wallStyle!=3;
                wall.height=p.wallStyle==3 ? p.wallHeight : 0.f;
                if(p.wallStyle!=0 || p.wallThickness==0)piece.walls.push_back(wall);

                if(p.wallStyle==3)continue;
                MeshGroup& g = piece.Group(p.wallTexture);
                run = 0.0f;
                for (size_t k = 0; k + 1 < outer.size(); ++k) {
                    const float step = Length(outer[k + 1] - outer[k]);
                    const float v0 = run / p.wallTextureLength, v1 = (run + step) / p.wallTextureLength;
                    const Vec3 base = rise(k,false), next = rise(k+1,false);
                    const Vec3 lift{0,0,p.wallHeight};
                    WallShell(g,piece,{outer[k]+base,outer[k]+base+lift,outer[k+1]+next+lift,outer[k+1]+next},
                              outward[k],outward[k+1],outward[k]*-1.f,p.wallStyle==0 ? p.wallThickness : 0.f,
                              v0,v1,color,p.wallQuarterTurns,false,false);
                    run += step;
                }
            }
        }

        if (!FillJunctionSurface(piece, outline)) {
            // Overlapping mouths on a short or tightly curved arm cannot be
            // connected by separate fillets. Use the exterior of the swept roads.
            MeshPiece ribbons;
            ribbons.name = piece.name;
            ribbons.node = nodeId;
            buildRibbonJunction(ribbons, true);
            piece = std::move(ribbons);
        }
        pieces.push_back(std::move(piece));
    }
    // Draw the hatch marks at the actual nose, including the part of the
    // approach that was trimmed and replaced by the junction deck.
    for (const auto& [hub, ends] : junctions) {
        const Segment* approach=nullptr;
        std::vector<const Segment*> mergeRamps;
        for (const auto& end : ends) {
            const auto* road=FindSegment(end.segment);
            if (road->ArmAt(hub)==BranchArm::Approach) approach=road;
            if (road->ArmAt(hub)==BranchArm::MergeRamp) mergeRamps.push_back(road);
        }
        if (!approach || mergeRamps.empty()) continue;
        const auto deck=std::find_if(pieces.begin(),pieces.end(),[hub](const MeshPiece& p){return p.node==hub;});
        const MeshPiece noDeck;
        const auto curve=CurveOf(*approach);
        auto stations=Stations(curve,0,1);
        ApplyBanking(approach->profile,curve,stations,EaseBankAt(*approach,approach->a),EaseBankAt(*approach,approach->b),
                     NodeBankAt(*approach,approach->a),NodeBankAt(*approach,approach->b));
        for (auto& st : stations) st.point=st.At(approach->ShiftAt(st.t),0);
        MeshPiece gore;
        gore.segment=approach->id;
        gore.name="ROAD_GORE_"+std::to_string(hub);
        const bool end=approach->b==hub;
        for (const auto* ramp : mergeRamps)
            MergeLanePaint(*approach,end,(ramp->a==hub)==end,stations,deck==pieces.end() ? noDeck : *deck,w2cJunctions_,gore);
        if (gore.VertexCount()) pieces.push_back(std::move(gore));
    }
    LightPieces(pieces, poles, [this](const MeshPiece& piece) -> const RoadProfile* {
        if (piece.segment) {
            const Segment* segment = FindSegment(piece.segment);
            return segment ? &segment->profile : nullptr;
        }
        for (const Segment& segment : segments_)
            if (segment.a == piece.node || segment.b == piece.node) return &segment.profile;
        return nullptr;
    }, light_.get());
    for(const auto& road:segments_) {
        const auto& p=road.profile;
        if(!p.guideSign || road.routeOnly)continue;
        const auto curve=CurveOf(road);const float t=p.guideFraction;
        const Vec3 forward=HorizontalDirection(curve.Tangent(t)), right=RightOf(forward);
        const float side=p.guideLeft ? -1.f : 1.f;
        const Vec3 along=right*side,front=forward*-side,up{0,0,1};
        const auto legend=MakeSignLegend(p.guideText,p.guideNumber,p.guideBadge);
        constexpr float pixel=.038f;
        const float width=legend.width*pixel+.18f,height=legend.height*pixel+.18f;
        const float lateral=(road.WidthAt(t)*.5f+(p.Walk(int(side)) ? road.WalkAt(t) : 0.f)+1.f+width*.5f)*side;
        const float bank=Radians(BankAt(road,t));
        const Vec3 origin=curve.At(t)+right*(lateral*std::cos(bank))+up*(lateral*std::sin(bank));
        MeshPiece board;board.name="ROAD_SIGN_"+std::to_string(road.id);board.segment=road.id;
        auto& g=board.Group(p.sidewalkTexture);
        const auto face=[&](Vec3 a,Vec3 b,Vec3 c,Vec3 d,Vec3 n,u32 colour) {
            AddQuad(g,Vertex(a,n,.5f,.5f,colour),Vertex(b,n,.5f,.5f,colour),
                      Vertex(c,n,.5f,.5f,colour),Vertex(d,n,.5f,.5f,colour),n);
        };
        const auto point=[&](float x,float y,float depth){return origin+along*x+up*y+front*depth;};
        const auto box=[&](float left,float rightX,float bottom,float top,float back,float nose,u32 colour,bool frontFace=true) {
            Vec3 a=point(left,bottom,nose),b=point(rightX,bottom,nose),c=point(rightX,top,nose),d=point(left,top,nose);
            const Vec3 depth=front*(back-nose);
            if(frontFace)face(a,b,c,d,front,colour);
            face(a+depth,b+depth,c+depth,d+depth,front*-1.f,colour);
            face(a,d,d+depth,a+depth,along*-1.f,colour);face(b,c,c+depth,b+depth,along,colour);
            face(c,d,d+depth,c+depth,up,colour);face(a,b,b+depth,a+depth,up*-1.f,colour);
        };
        for(float x:{-width*.32f,width*.32f}) {
            box(x-.055f,x+.055f,0,2.3f,-.15f,-.055f,0xffbbbbbb);
            board.walls.push_back({{point(x-.055f,0,-.15f),point(x+.055f,0,-.15f),point(x+.055f,0,-.055f),
                                     point(x-.055f,0,-.055f),point(x-.055f,0,-.15f)},false,2.3f,kSurfaceWall});
        }
        constexpr u32 green=0xff176846, white=0xffffffff;
        const float left=-width*.5f, rightEdge=width*.5f, bottom=2.2f, top=bottom+height;
        box(left,rightEdge,bottom,top,-.06f,.02f,green,false);
        // Tile the actual front face. Coplanar overlays shimmer at oblique angles.
        const auto tile=[&](float x0,float x1,float z0,float z1,u32 colour) {
            if(x1<=x0 || z1<=z0)return;
            face(point(x0,z0,.02f),point(x1,z0,.02f),point(x1,z1,.02f),point(x0,z1,.02f),front,colour);
        };
        tile(left,rightEdge,top-.09f,top,green);
        tile(left,rightEdge,bottom,top-.09f-legend.height*pixel,green);
        size_t span=0;
        for(int row=0;row<legend.height;++row) {
            const float z1=top-.09f-row*pixel, z0=top-.09f-(row+1)*pixel;
            float cursor=left;
            while(span<legend.ink.size() && legend.ink[span].y==row) {
                const auto& ink=legend.ink[span++];
                const float x0=left+.09f+ink.x*pixel, x1=left+.09f+ink.end*pixel;
                tile(cursor,x0,z0,z1,green);
                tile(x0,x1,z0,z1,white);
                cursor=x1;
            }
            tile(cursor,rightEdge,z0,z1,green);
        }
        pieces.push_back(std::move(board));
    }
    for (const auto& area:dirtAreas_) {
        const auto shape=DirtShape(area);
        if (shape.triangles.empty()) continue;
        MeshPiece piece;piece.dirtArea=area.id;piece.name="ROAD_DIRT_"+std::to_string(area.id);
        auto& soil=piece.Group(area.texture);
        for (const auto p:shape.outline) soil.vertices.push_back(Vertex(p,{0,0,1},p.x/8.f,p.y/8.f,Grey(.5f)));
        for (const auto& tri:shape.triangles) {
            soil.indices.insert(soil.indices.end(),tri.begin(),tri.end());
            piece.areas.push_back({{shape.outline[tri[0]],shape.outline[tri[1]],shape.outline[tri[2]]},area.surface});
        }
        pieces.push_back(std::move(piece));
        DirtWalls(area,shape,pieces);
    }
    for(const auto& line:collisionLines_) {
        const auto points=CollisionLinePoints(line);if(points.size()<2)continue;
        MeshPiece piece;piece.name="ROAD_COLLISION_"+std::to_string(line.id);piece.segment=line.road;
        piece.walls.push_back({points,false,line.height,kSurfaceWall});
        if(!line.shifts.empty()) {
            const auto base=CollisionLinePoints(line,false);
            if(base.size()==points.size())piece.strips.push_back({base,points,kSurfaceSidewalk});
        }
        pieces.push_back(std::move(piece));
    }
    if (std::any_of(segments_.begin(),segments_.end(),[](const Segment& s){return !s.routeOnly && s.profile.bridge;})) {
        // Use the finished surfaces, including junction trims, sidewalks and dirt polygons.
        struct Floor {u32 owner;Vec3 a,b,c;};
        std::vector<Floor> floors;
        std::map<std::pair<int,int>,std::vector<size_t>> grid;
        std::vector<size_t> large;
        const auto cell=[](float x){return int(std::floor(x/48.f));};
        const auto add=[&](u32 owner,Vec3 a,Vec3 b,Vec3 c) {
            const auto id=floors.size();floors.push_back({owner,a,b,c});
            const auto lo=Min(a,Min(b,c)),hi=Max(a,Max(b,c));
            const int x0=cell(lo.x),x1=cell(hi.x),y0=cell(lo.y),y1=cell(hi.y);
            if ((1.+x1-x0)*(1.+y1-y0)>512) {large.push_back(id);return;}
            for (int x=x0;x<=x1;++x) for (int y=y0;y<=y1;++y) grid[{x,y}].push_back(id);
        };
        for (const auto& piece:pieces) {
            for (const auto& s:piece.strips) for (size_t i=1;i<std::min(s.left.size(),s.right.size());++i) {
                add(piece.segment,s.left[i-1],s.right[i-1],s.left[i]);
                add(piece.segment,s.right[i-1],s.right[i],s.left[i]);
            }
            for (const auto& area:piece.areas) {
                const auto& p=area.outline;
                if (p.size()==3) add(piece.segment,p[0],p[1],p[2]);
                else for (const auto& t:TriangulateOutline(p)) add(piece.segment,p[t[0]],p[t[1]],p[t[2]]);
            }
        }
        for (const auto& s:segments_) {
            const auto stations=sections.find(s.id);
            if (!s.profile.bridge || stations==sections.end() || stations->second.size()<2) continue;
            const auto blocked=[&](const Aabb& box) {
                const auto touches=[&](size_t i){const auto& f=floors[i];return f.owner!=s.id && TriangleTouchesBox(f.a,f.b,f.c,box);};
                if (std::any_of(large.begin(),large.end(),touches)) return true;
                for (int x=cell(box.min.x);x<=cell(box.max.x);++x) for (int y=cell(box.min.y);y<=cell(box.max.y);++y) {
                    const auto it=grid.find({x,y});
                    if (it!=grid.end() && std::any_of(it->second.begin(),it->second.end(),touches)) return true;
                }
                return pavedSurface_ && pavedSurface_(box);
            };
            MeshPiece pillars;pillars.name="ROAD_P"+std::to_string(s.id);pillars.segment=s.id;
            PlacePillars(s,stations->second,ground_,modelBounds_,pillars,poles,blocked);
            if (pillars.VertexCount() || !pillars.walls.empty()) pieces.push_back(std::move(pillars));
        }
    }
    if (w2cJunctions_) {
        for (auto& piece : pieces) {
            for (auto& group : piece.groups) {
                if (group.texture == "RDP_INTERSECTMIDTILE")
                    group.texture = "RO_GENFILL_CRK";
                else if (group.texture == "RDP_ROADSTRIP_MC")
                    group.texture = "TRNS_ALL_LZ_PAVEMENTB_YDIAL_01";
            }
        }
    }
    if (polesOut) *polesOut = std::move(poles);
    return pieces;
}

// ---------------------------------------------------------------------------

namespace {

std::string Token(const std::string& text) { return text.empty() ? "-" : text; }
std::string Untoken(const std::string& text) { return text == "-" ? std::string() : text; }

} // namespace

bool Network::Save(const std::wstring& path) const {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "FRSROADS 2\n";
    out << "# node <id> <x> <y> <z> <hasHeading> <heading> <crosswalks>\n";
    out << "# segment <id> <a> <b> <lanesForward> <lanesBackward> <laneWidth> <textureLength> <laneCentre> "
           "<laneInner> <sidewalkWidth> <sidewalkHeight> <sidewalkTexture> <wallLeft> <wallRight> "
           "<wallHeight> <wallTexture> <wallTextureLength> <unused> <poleModel> <poleSpacing> <poleSides> "
           "<poleInset> <poleTurn> <ambient> <lampColor> <lampRadius> <lampStrength> <handleA> <handleB> <bridge> "
           "<deckThickness> <pillarSpacing> <pillarWidth> <deckTexture> <pillarTexture>\n";
    char line[1024];
    for (const Node& n : nodes_) {
        std::snprintf(line, sizeof(line), "node %u %.4f %.4f %.4f %d %.3f %d %u %.4f\n", n.id, n.position.x,
                      n.position.y, n.position.z, n.hasHeading ? 1 : 0, n.heading, n.crosswalks ? 1 : 0, n.follow,
                      n.followOffset);
        out << line;
        // Node pitch is appended as an optional extension below, keeping older
        // node rows readable by the current parser.
        if (n.hasPitch) out << "pitch " << n.id << " " << n.pitch << "\n";
        if (n.bank) out << "bank " << n.id << " " << *n.bank << " " << n.bankHeading << "\n";
        if(n.roadWidth || n.medianWidth)out<<"nodewidth "<<n.id<<" "<<bool(n.roadWidth)<<" "<<n.roadWidth.value_or(0)
            <<" "<<bool(n.medianWidth)<<" "<<n.medianWidth.value_or(0)<<"\n";
        if(n.walkWidth || n.tunnelHeight)out<<"nodestructure "<<n.id<<" "<<bool(n.walkWidth)<<" "<<n.walkWidth.value_or(0)
            <<" "<<bool(n.tunnelHeight)<<" "<<n.tunnelHeight.value_or(0)<<"\n";
        if(n.lanesForward||n.lanesBackward)out<<"nodelanes "<<n.id<<" "<<bool(n.lanesForward)<<" "<<n.lanesForward.value_or(0)
            <<" "<<bool(n.lanesBackward)<<" "<<n.lanesBackward.value_or(0)<<" "<<n.laneHeading<<"\n";
        if(n.signalMode || n.stopLine || n.turnArrows || n.stopSetback!=1.f || n.dividerStyle)
            out<<"junctionpaint "<<n.id<<" "<<n.signalMode<<" "<<n.stopLine<<" "<<n.turnArrows<<" "<<n.stopSetback<<" "<<n.dividerStyle<<"\n";
        if(n.expansionJoint) out << "joint " << n.id << "\n";
        if(n.junctionStyle||n.junctionLength!=60)out<<"junction "<<n.id<<" "<<n.junctionStyle<<" "<<n.junctionLength<<"\n";
    }
    for (const auto& node : nodes_) if (node.branchMouth) out << "branchmouth " << node.id << "\n";
    for (const Segment& s : segments_) {
        const RoadProfile& p = s.profile;
        std::snprintf(line, sizeof(line),
                      "segment %u %u %u %d %d %.3f %.3f %s %s %.3f %.3f %s %d %d %.3f %s %.3f 0 %s %.3f %d %.3f %.3f "
                      "%06X %06X %.3f %.3f %.3f %.3f %d %.3f %.3f %.3f %s %s\n",
                      s.id, s.a,
                      s.b, p.lanesForward, p.lanesBackward, p.laneWidth, p.textureLength,
                      Token(p.laneCentre).c_str(), Token(p.laneInner).c_str(), p.sidewalkWidth, p.sidewalkHeight,
                      Token(p.sidewalkTexture).c_str(), p.wallLeft ? 1 : 0, p.wallRight ? 1 : 0, p.wallHeight,
                      Token(p.wallStyle==3 ? std::string{} : p.wallTexture).c_str(), p.wallTextureLength, Token(p.poleModel).c_str(), p.poleSpacing,
                      p.poleSides, p.poleInset, p.poleTurn, p.ambient & 0xFFFFFF, p.lampColor & 0xFFFFFF,
                      p.lampRadius, p.lampStrength, s.handleA, s.handleB, p.bridge ? 1 : 0, p.deckThickness,
                      p.pillarSpacing, p.pillarWidth, Token(p.deckTexture).c_str(), Token(p.pillarTexture).c_str());
        std::string text = line;
        if (!text.empty() && text.back() == '\n') text.pop_back();
        char banking[512];
        std::snprintf(banking, sizeof(banking), " %d %d %.3f %.3f %.3f %d %.3f %.3f %s %d %d %d %s %.3f %.3f %d %d %.3f",
                      p.keepGround ? 1 : 0, p.bankMode, p.bankMax, p.designSpeed, p.bankAngle, p.medianType,
                      p.medianWidth, p.medianHeight, Token(p.medianTexture).c_str(), p.sidewalkLeft ? 1 : 0,
                      p.sidewalkRight ? 1 : 0, p.wallStyle, Token(p.wallModel).c_str(), p.wallModelSpacing,
                      p.wallModelTurn, p.traffic ? 1 : 0, p.gps ? 1 : 0, p.speedLimit);
        out << text << banking << " " << p.pillarCount << " " << Token(p.pillarModel) << " " << p.pillarModelTurn
            << " " << (s.liftSetA ? 1 : 0) << " " << s.liftA << " " << (s.liftSetB ? 1 : 0) << " " << s.liftB << " "
            << p.taperLength << " " << s.shift << " " << p.tieSlopeA << " " << p.tieSlopeB
            << " " << p.tunnelStyle << " " << p.tunnelClearance << " " << Token(p.tunnelRoofTexture)
            << " " << p.deckStyle;
        if (s.directionA || s.directionB || s.widthA || s.widthB || s.raceTraffic || s.routeOnly)
            out << " " << bool(s.directionA) << " " << s.directionA.value_or(0.0f) << " "
                << bool(s.directionB) << " " << s.directionB.value_or(0.0f);
        if (s.widthA || s.widthB || s.raceTraffic || s.routeOnly)
            out << " " << s.widthA.value_or(0.0f) << " " << s.widthB.value_or(0.0f) << " " << s.raceTraffic
                << " " << s.routeOnly;
        out << "\n";
        for (int end = 0; end < 2; ++end) {
            const auto& offset = s.branchAnchor[end];
            if (Length(offset) > .00001f)
                out << "branchanchor " << s.id << " " << end << " " << offset.x << " " << offset.y << " " << offset.z << "\n";
        }
        if (s.shiftB) out << "endshift " << s.id << " " << *s.shiftB << "\n";
        if (s.branchArms[0] != BranchArm::None || s.branchArms[1] != BranchArm::None)
            out << "brancharms " << s.id << " " << int(s.branchArms[0]) << " " << int(s.branchArms[1]) << "\n";
        for(int end=0;end<2;++end) for(int lane=0;lane<7;++lane)
            if(s.laneTurns[end][lane]) out<<"laneturn "<<s.id<<" "<<end<<" "<<lane<<" "<<s.laneTurns[end][lane]<<"\n";
        if(p.guideSign || !p.guideText.empty() || !p.guideNumber.empty() || p.guideLeft || p.guideFraction!=.5f || p.guideBadge!=1)
            out<<"guidesign "<<s.id<<" "<<p.guideSign<<" "<<p.guideLeft<<" "<<p.guideFraction<<" "<<p.guideBadge
               <<" "<<std::quoted(p.guideText)<<" "<<std::quoted(p.guideNumber)<<"\n";
        const bool surfaceRotation = p.medianQuarterTurns || p.sidewalkQuarterTurns;
        if (surfaceRotation || p.wallThickness || p.wallQuarterTurns || p.roofQuarterTurns || p.pillarShape || p.pillarLength) {
            out<<"structure "<<s.id<<" "<<p.wallThickness<<" "<<p.wallQuarterTurns<<" "<<p.roofQuarterTurns
               <<" "<<p.pillarShape<<" "<<p.pillarLength;
            if (surfaceRotation) out<<" "<<p.medianQuarterTurns<<" "<<p.sidewalkQuarterTurns;
            out<<"\n";
        }
        if (p.sideRoad || p.sidewalkSurface != kSurfaceSidewalk)
            out << "walksurface " << s.id << " " << p.sideRoad << " " << int(p.sidewalkSurface) << "\n";
        if (!p.pillarsEnabled) out << "nopillars " << s.id << "\n";
        if (!p.centrePostModel.empty() || p.centrePostSpacing!=8.f)
            out<<"centreposts "<<s.id<<" "<<Token(p.centrePostModel)<<" "<<p.centrePostSpacing<<"\n";
        if(p.lampHeight!=7||p.lampReach!=2||p.tunnelLights||!p.tunnelLightModel.empty()||p.tunnelLightSpacing!=12||p.tunnelLightOffset!=0||p.tunnelLightDrop!=.25f||p.tunnelLightTurn||p.tunnelLightPitch||p.tunnelLightRoll)
            out<<"lighting "<<s.id<<" "<<p.lampHeight<<" "<<p.lampReach<<" "<<p.tunnelLights<<" "<<Token(p.tunnelLightModel)
                <<" "<<p.tunnelLightSpacing<<" "<<p.tunnelLightOffset<<" "<<p.tunnelLightDrop<<" "<<p.tunnelLightTurn<<" "<<p.tunnelLightPitch<<" "<<p.tunnelLightRoll<<"\n";
        if(s.medianA || s.medianB)out<<"median "<<s.id<<" "<<bool(s.medianA)<<" "<<s.medianA.value_or(0)
            <<" "<<bool(s.medianB)<<" "<<s.medianB.value_or(0)<<"\n";
        for(bool height:{false,true}) {
            const auto a=height ? s.heightA : s.walkA,b=height ? s.heightB : s.walkB;
            if(a||b)out<<(height ? "clearance " : "walkwidth ")<<s.id<<" "<<bool(a)<<" "<<a.value_or(0)<<" "<<bool(b)<<" "<<b.value_or(0)<<"\n";
        }
    }
    for (const Segment& s:segments_)if(s.forwardA||s.forwardB||s.backwardA||s.backwardB) {
        out<<"lanes "<<s.id;
        for(const auto count:{s.forwardA,s.forwardB,s.backwardA,s.backwardB})out<<" "<<bool(count)<<" "<<count.value_or(0);
        out<<"\n";
    }
    for (const GameJunction& j : gameJunctions_) {
        std::snprintf(line, sizeof(line),
                      "gjunction %u %.4f %.4f %.4f %.5f %.5f %d %.4f %.4f %.4f %.4f %.4f %.4f %s %s %d",
                      j.node, j.centre.x, j.centre.y, j.centre.z, j.forward.x, j.forward.y, j.side, j.halfRoad,
                      j.walkNear, j.walkFar, j.walkHeight, j.zStart, j.zEnd, Token(j.walkTextureNear).c_str(),
                      Token(j.walkTextureFar).c_str(), j.crosswalks ? 1 : 0);
        out << line;
        for (const UvMap* map : { &j.uvNear, &j.uvFar }) {
            std::snprintf(line, sizeof(line), " %d %.4f %.4f %.6f %.6f %.6f %.6f %.6f %.6f", map->valid ? 1 : 0,
                          map->origin.x, map->origin.y, map->uv.x, map->uv.y, map->gu.x, map->gu.y, map->gv.x,
                          map->gv.y);
            out << line;
        }
        out << "\n";
    }
    for (const FaceJunction& j : faceJunctions_) {
        const UvMap& map = j.asphaltMap;
        std::snprintf(line, sizeof(line),
                      "fjunction %u %.3f %.5f %.5f %s %d %.4f %.4f %.6f %.6f %.6f %.6f %.6f %.6f %s\n", j.node, j.fillet,
                      j.gameForward.x, j.gameForward.y, Token(j.asphalt).c_str(), map.valid ? 1 : 0, map.origin.x,
                      map.origin.y, map.uv.x, map.uv.y, map.gu.x, map.gu.y, map.gv.x, map.gv.y, Token(j.model).c_str());
        out << line;
        for (const GameFace& f : j.faces) {
            std::snprintf(line, sizeof(line), "fface %u", j.node);
            out << line;
            for (int k = 0; k < 3; ++k) {
                std::snprintf(line, sizeof(line), " %.4f %.4f %.4f %.6f %.6f", f.p[k].x, f.p[k].y, f.p[k].z, f.uv[k].x,
                              f.uv[k].y);
                out << line;
            }
            out << " " << Token(f.texture) << "\n";
        }
    }
    for (const GameCut& c : cuts_) {
        std::snprintf(line, sizeof(line), "cut %u %.4f %.4f %.4f %.5f %.5f %.4f %.4f\n", c.node, c.centre.x, c.centre.y,
                      c.centre.z, c.forward.x, c.forward.y, c.halfLength, c.halfWidth);
        out << line;
    }
    for (const auto& a:dirtAreas_) {
        out<<"dirtarea "<<a.id<<' '<<int(a.surface)<<' '<<a.texture<<' '<<a.sides.size()<<std::setprecision(9);
        for (const auto& s:a.sides) out<<' '<<s.road<<' '<<s.side<<' '<<s.from<<' '<<s.to<<' '<<s.bend.x<<' '<<s.bend.y<<' '<<s.bend.z;
        out<<'\n';
        out<<"dirtwall "<<a.id<<' '<<a.wallHeight<<' '<<a.wallThickness<<' '<<a.wallTexture<<'\n';
        for(size_t i=0;i<a.sides.size();++i) {
            const auto& s=a.sides[i];
            out<<"dirtlink "<<a.id<<' '<<i<<' '<<s.edgeWall<<' '<<s.linkWall<<' '<<s.knots.size();
            for(const auto& k:s.knots) out<<' '<<k.t<<' '<<k.offset.x<<' '<<k.offset.y<<' '<<k.offset.z;
            out<<'\n';
        }
    }
    for(const auto& wall:collisionLines_) {
        out<<"collisionline "<<wall.id<<' '<<wall.road<<' '<<wall.side<<' '<<wall.height<<' '<<wall.offset<<' '<<wall.snapObjects<<' '<<wall.snapDistance<<' '<<wall.points.size()<<' '<<wall.shifts.size()<<'\n';
        for(const auto& p:wall.points)out<<"collisionpoint "<<wall.id<<' '<<p.x<<' '<<p.y<<' '<<p.z<<'\n';
        for(float shift:wall.shifts)out<<"collisionshift "<<wall.id<<' '<<shift<<'\n';
    }
    return (bool)out;
}

void Network::ReplaceLayout(Network&& source) {
    nodes_ = std::move(source.nodes_);
    segments_ = std::move(source.segments_);
    cuts_ = std::move(source.cuts_);
    gameJunctions_ = std::move(source.gameJunctions_);
    faceJunctions_ = std::move(source.faceJunctions_);
    collisionLines_ = std::move(source.collisionLines_);
    dirtAreas_=std::move(source.dirtAreas_);
    nextId_ = source.nextId_;
    SetDirty();
}

bool Network::Load(const std::wstring& path) {
    Clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string text;
    u32 highest = 0;
    while (std::getline(in, text)) {
        if (!text.empty() && text.back() == '\r') text.pop_back();
        if (text.empty() || text[0] == '#') continue;
        std::istringstream line(text);
        std::string kind;
        line >> kind;
        if (kind == "endshift") {
            u32 id; float shift;
            if (!(line >> id >> shift) || !std::isfinite(shift) || !FindSegment(id)) return false;
            FindSegment(id)->shiftB = shift;
        } else if (kind == "branchmouth") {
            u32 id;
            if (!(line >> id) || !FindNode(id)) return false;
            FindNode(id)->branchMouth = true;
        } else if (kind == "branchanchor") {
            u32 id; int end; Vec3 offset;
            if (!(line >> id >> end >> offset.x >> offset.y >> offset.z) || !FindSegment(id) ||
                end < 0 || end > 1 || !std::isfinite(Length(offset))) return false;
            FindSegment(id)->branchAnchor[end] = offset;
        } else if (kind == "brancharms") {
            u32 id; int a, b;
            if (!(line >> id >> a >> b) || a < 0 || b < 0 || a > int(BranchArm::MergeRamp)
                || b > int(BranchArm::MergeRamp) || !FindSegment(id)) return false;
            FindSegment(id)->branchArms = {BranchArm(a), BranchArm(b)};
        } else if(kind=="guidesign") {
            u32 id; if(!(line>>id))return false;
            auto* segment=FindSegment(id);if(!segment)return false;
            auto& p=segment->profile;
            if(!(line>>p.guideSign>>p.guideLeft>>p.guideFraction>>p.guideBadge>>std::quoted(p.guideText)>>std::quoted(p.guideNumber))
               || !(p.guideFraction>=0 && p.guideFraction<=1) || p.guideBadge<0 || p.guideBadge>2
               || p.guideText.size()>96 || p.guideNumber.size()>6)return false;
        } else if(kind=="structure") {
            u32 id; if(!(line>>id))return false;
            auto* segment=FindSegment(id); if(!segment)return false;
            auto& p=segment->profile;
            if(!(line>>p.wallThickness>>p.wallQuarterTurns>>p.roofQuarterTurns>>p.pillarShape>>p.pillarLength)
               || !(p.wallThickness>=0 && p.wallThickness<=20) || p.wallQuarterTurns<0 || p.wallQuarterTurns>3
               || p.roofQuarterTurns<0 || p.roofQuarterTurns>3 || p.pillarShape<0 || p.pillarShape>2
               || !(p.pillarLength>=0 && p.pillarLength<=500)) return false;
            line >> std::ws;
            if (!line.eof() && (!(line >> p.medianQuarterTurns >> p.sidewalkQuarterTurns)
                || p.medianQuarterTurns < 0 || p.medianQuarterTurns > 3
                || p.sidewalkQuarterTurns < 0 || p.sidewalkQuarterTurns > 3)) return false;
        } else if (kind == "walksurface") {
            u32 id; int side, material;
            if (!(line >> id >> side >> material) || (side != 0 && side != 1)) return false;
            auto* road = FindSegment(id);
            if (!road || (material != kSurfaceRoad && material != kSurfaceSidewalk && material != kSurfaceGrass && material != 8 && material != 9)) return false;
            road->profile.SetSideRoad(side != 0);
            road->profile.sidewalkSurface = u8(material);
        } else if (kind == "nopillars") {
            u32 id;
            if (!(line >> id) || !FindSegment(id)) return false;
            FindSegment(id)->profile.pillarsEnabled = false;
        } else if(kind=="centreposts") {
            u32 id; std::string model; float spacing;
            if(!(line>>id>>model>>spacing) || !(spacing>=1 && spacing<=1000))return false;
            auto* segment=FindSegment(id); if(!segment)return false;
            segment->profile.centrePostModel=Untoken(model); segment->profile.centrePostSpacing=spacing;
        } else if(kind=="lighting") {
            u32 id=0;int on=0;std::string model;line>>id;auto* s=FindSegment(id);if(!s)return false;auto& p=s->profile;
            line>>p.lampHeight>>p.lampReach>>on>>model>>p.tunnelLightSpacing>>p.tunnelLightOffset>>p.tunnelLightDrop>>p.tunnelLightTurn>>p.tunnelLightPitch>>p.tunnelLightRoll;
            if(!line||on<0||on>1)return false;
            for(float value:{p.lampHeight,p.lampReach,p.tunnelLightSpacing,p.tunnelLightOffset,p.tunnelLightDrop,p.tunnelLightTurn,p.tunnelLightPitch,p.tunnelLightRoll})if(!std::isfinite(value))return false;
            if(p.lampHeight<0||p.lampHeight>100||std::abs(p.lampReach)>50||p.tunnelLightSpacing<2||p.tunnelLightSpacing>500||std::abs(p.tunnelLightOffset)>100||p.tunnelLightDrop<0||p.tunnelLightDrop>30)return false;
            p.tunnelLights=on!=0;p.tunnelLightModel=Untoken(model);
        } else if (kind=="dirtarea") {
            DirtArea a;int material;size_t count;
            if (!(line>>a.id>>material>>a.texture>>count) || !a.id || count<2 ||
                (material!=8 && material!=9 && material!=kSurfaceGrass && material!=kSurfaceRoad) ||
                FindSegment(a.id) || FindNode(a.id) || std::any_of(dirtAreas_.begin(),dirtAreas_.end(),[&](const auto& old){return old.id==a.id;})) return false;
            a.surface=u8(material);
            for (size_t i=0;i<count;++i) {
                DirtSide s;
                if (!(line>>s.road>>s.side>>s.from>>s.to>>s.bend.x>>s.bend.y>>s.bend.z) || !FindSegment(s.road) ||
                    (s.side!=-1 && s.side!=1) || !(s.from>=0 && s.from<=1 && s.to>=0 && s.to<=1) || !std::isfinite(Length(s.bend))) return false;
                a.sides.push_back(s);
            }
            highest=std::max(highest,a.id);dirtAreas_.push_back(std::move(a));
        } else if (kind=="dirtlink" || kind=="dirtwall") {
            u32 id;
            if (!(line>>id)) return false;
            auto area=std::find_if(dirtAreas_.begin(),dirtAreas_.end(),[&](const auto& item){return item.id==id;});
            if (area==dirtAreas_.end()) return false;
            if (kind=="dirtwall") {
                if (!(line>>area->wallHeight>>area->wallThickness>>area->wallTexture) ||
                    !(area->wallHeight>=.1f && area->wallHeight<=100 && area->wallThickness>=.05f && area->wallThickness<=20)) return false;
            } else {
                size_t i,count;
                if (!(line>>i) || i>=area->sides.size()) return false;
                auto& side=area->sides[i];
                if (!(line>>side.edgeWall>>side.linkWall>>count)) return false;
                side.knots.clear();float previous=0;
                for (size_t n=0;n<count;++n) {
                    DirtKnot k;
                    if (!(line>>k.t>>k.offset.x>>k.offset.y>>k.offset.z) || !(k.t>previous && k.t<1) ||
                        !std::isfinite(Length(k.offset))) return false;
                    side.knots.push_back(k);previous=k.t;
                }
            }
        } else if(kind=="collisionline") {
            CollisionLine wall;int snap=0;size_t points=0,shifts=0;
            line>>wall.id>>wall.road>>wall.side>>wall.height>>wall.offset>>snap>>wall.snapDistance>>points>>shifts;
            if(!line||!wall.id||points>10000||shifts>10000||!std::isfinite(wall.height)||wall.height<.1f||wall.height>100||
                !std::isfinite(wall.offset)||std::abs(wall.offset)>50||!std::isfinite(wall.snapDistance)||wall.snapDistance<0||wall.snapDistance>10)return false;
            wall.snapObjects=snap!=0;wall.side=wall.side<0 ? -1 : 1;collisionLines_.push_back(wall);highest=std::max(highest,wall.id);
        } else if(kind=="collisionpoint"||kind=="collisionshift") {
            u32 id=0;line>>id;auto* wall=FindCollisionLine(id);if(!wall)return false;
            if(kind=="collisionpoint") {Vec3 p;line>>p.x>>p.y>>p.z;if(!line||!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z)||wall->points.size()>=10000)return false;wall->points.push_back(p);}
            else {float shift=0;line>>shift;if(!line||!std::isfinite(shift)||shift< -10||shift>10||wall->shifts.size()>=10000)return false;wall->shifts.push_back(shift);}
        } else if(kind=="junctionpaint") {
            u32 id; int mode, stop, arrows; float setback;
            if(!(line>>id>>mode>>stop>>arrows>>setback) || mode<0 || mode>2 ||
               stop<0 || stop>1 || arrows<0 || arrows>1 || !(setback>=.25f && setback<=12.f)) return false;
            auto* node=FindNode(id); if(!node)return false;
            node->signalMode=mode; node->stopLine=stop!=0; node->turnArrows=arrows!=0; node->stopSetback=setback;
            if(!(line>>node->dividerStyle) || node->dividerStyle<0 || node->dividerStyle>2)return false;
        } else if(kind=="laneturn") {
            u32 id; int end,lane,mask;
            if(!(line>>id>>end>>lane>>mask)||end<0||end>1||lane<0||lane>=7||mask<0||mask>7)return false;
            auto* road=FindSegment(id); if(!road)return false;
            road->laneTurns[end][lane]=mask;
        } else if(kind=="joint") {
            u32 id=0;
            if (!(line >> id) || !FindNode(id)) return false;
            FindNode(id)->expansionJoint = true;
        } else if(kind=="junction") {
            u32 id=0;int style=0;float length=0;line>>id>>style>>length;auto* n=FindNode(id);
            if(!line||!n||style<0||style>2||!std::isfinite(length)||length<10||length>300)return false;
            n->junctionStyle=style;n->junctionLength=length;
        } else if (kind == "node") {
            Node n;
            int heading = 0;
            line >> n.id >> n.position.x >> n.position.y >> n.position.z >> heading >> n.heading;
            if (!line) continue;
            n.hasHeading = heading != 0;
            int crosswalks = 0;
            if (line >> crosswalks) n.crosswalks = crosswalks != 0;
            line >> n.follow >> n.followOffset;
            nodes_.push_back(n);
            highest = std::max(highest, n.id);
        } else if (kind == "gjunction") {
            GameJunction j;
            std::string nearTexture, farTexture;
            int crosswalks = 0;
            line >> j.node >> j.centre.x >> j.centre.y >> j.centre.z >> j.forward.x >> j.forward.y >> j.side >>
                j.halfRoad >> j.walkNear >> j.walkFar >> j.walkHeight >> j.zStart >> j.zEnd >> nearTexture >> farTexture >> crosswalks;
            for (UvMap* map : { &j.uvNear, &j.uvFar }) {
                int valid = 0;
                line >> valid >> map->origin.x >> map->origin.y >> map->uv.x >> map->uv.y >> map->gu.x >> map->gu.y >>
                    map->gv.x >> map->gv.y;
                map->valid = valid != 0;
            }
            if (!line) continue;
            j.walkTextureNear = Untoken(nearTexture);
            j.walkTextureFar = Untoken(farTexture);
            j.crosswalks = crosswalks != 0;
            gameJunctions_.push_back(j);
        } else if (kind == "fjunction") {
            FaceJunction j;
            std::string asphalt, model;
            int valid = 0;
            UvMap& map = j.asphaltMap;
            line >> j.node >> j.fillet >> j.gameForward.x >> j.gameForward.y >> asphalt >> valid >> map.origin.x >>
                map.origin.y >> map.uv.x >> map.uv.y >> map.gu.x >> map.gu.y >> map.gv.x >> map.gv.y >> model;
            if (!line) continue;
            map.valid = valid != 0;
            j.asphalt = Untoken(asphalt);
            j.model = Untoken(model);
            faceJunctions_.push_back(std::move(j));
        } else if (kind == "fface") {
            u32 node = 0;
            GameFace f;
            std::string texture;
            line >> node;
            for (int k = 0; k < 3; ++k) line >> f.p[k].x >> f.p[k].y >> f.p[k].z >> f.uv[k].x >> f.uv[k].y;
            line >> texture;
            if (!line) continue;
            f.texture = Untoken(texture);
            for (auto it = faceJunctions_.rbegin(); it != faceJunctions_.rend(); ++it)
                if (it->node == node) { it->faces.push_back(std::move(f)); break; }
        } else if (kind == "cut") {
            GameCut c;
            line >> c.node >> c.centre.x >> c.centre.y >> c.centre.z >> c.forward.x >> c.forward.y >> c.halfLength >>
                c.halfWidth;
            if (line) cuts_.push_back(c);
        } else if (kind == "pitch") {
            u32 id = 0; float pitch = 0;
            if (line >> id >> pitch) if (auto* node = FindNode(id)) {
                if (std::isfinite(pitch) && std::abs(pitch) <= 85) { node->hasPitch = true; node->pitch = pitch; }
            }
        } else if(kind=="nodelanes") {
            u32 id;int af,f,ab,b;float heading;
            if(line>>id>>af>>f>>ab>>b>>heading)if(auto* n=FindNode(id))if(f>=0&&f<=7&&b>=0&&b<=7&&std::isfinite(heading)) {
                if(af)n->lanesForward=f;if(ab)n->lanesBackward=b;n->laneHeading=heading;
            }
        } else if(kind=="lanes") {
            u32 id;if(line>>id)if(auto* s=FindSegment(id)) {
                for(auto* target:{&s->forwardA,&s->forwardB,&s->backwardA,&s->backwardB}) {
                    int has=0,count=0;if(!(line>>has>>count))break;if(has&&count>=0&&count<=7)*target=count;
                }
            }
        } else if(kind=="nodestructure" || kind=="walkwidth" || kind=="clearance") {
            u32 id=0;int a=0,b=0;float wa=0,wb=0;
            if(line>>id>>a>>wa>>b>>wb)if(std::isfinite(wa)&&std::isfinite(wb)) {
                if(kind=="nodestructure") {if(auto* n=FindNode(id)) {
                    if(a&&wa>=0&&wa<=30)n->walkWidth=wa;
                    if(b&&wb>=3.5f&&wb<=30)n->tunnelHeight=wb;
                }}else if(auto* s=FindSegment(id)) {
                    const float low=kind=="clearance" ? 3.5f : 0.f;
                    auto& x=kind=="clearance" ? s->heightA : s->walkA;
                    auto& y=kind=="clearance" ? s->heightB : s->walkB;
                    if(a&&wa>=low&&wa<=30)x=wa;
                    if(b&&wb>=low&&wb<=30)y=wb;
                }
            }
        } else if(kind=="nodewidth" || kind=="median") {
            u32 id=0;int a=0,b=0;float wa=0,wb=0;
            if(line>>id>>a>>wa>>b>>wb)if(std::isfinite(wa)&&std::isfinite(wb)) {
                if(kind=="nodewidth") {if(auto* n=FindNode(id)) {
                    if(a && wa>=1 && wa<=160)n->roadWidth=wa;
                    if(b && wb>=0 && wb<=60)n->medianWidth=wb;
                }} else if(auto* s=FindSegment(id)) {
                    if(a && wa>=0 && wa<=60)s->medianA=wa;
                    if(b && wb>=0 && wb<=60)s->medianB=wb;
                }
            }
        } else if (kind == "bank") {
            u32 id=0; float bank=0, heading=0;
            if (line >> id >> bank >> heading) if (auto* node=FindNode(id)) {
                if (std::isfinite(bank) && std::abs(bank)<=45 && std::isfinite(heading)) {
                    node->bank=bank; node->bankHeading=std::remainder(heading,360.f);
                }
            }
        } else if (kind == "segment") {
            Segment s;
            RoadProfile& p = s.profile;
            std::string centre, inner, walk, wall;
            int left = 0, right = 0;
            float unused = 0.0f;
            line >> s.id >> s.a >> s.b >> p.lanesForward >> p.lanesBackward >> p.laneWidth >> p.textureLength >>
                centre >> inner >> p.sidewalkWidth >> p.sidewalkHeight >> walk >> left >> right >> p.wallHeight >>
                wall >> p.wallTextureLength >> unused;
            if (!line) continue;
            // Version 2: the street lights and the light they bake.
            std::string pole, ambient, lamp;
            RoadProfile defaults;
            if (line >> pole >> p.poleSpacing >> p.poleSides >> p.poleInset >> p.poleTurn >> ambient >> lamp >>
                p.lampRadius >> p.lampStrength) {
                p.poleModel = Untoken(pole);
                p.ambient = (u32)std::strtoul(ambient.c_str(), nullptr, 16) & 0xFFFFFF;
                p.lampColor = (u32)std::strtoul(lamp.c_str(), nullptr, 16) & 0xFFFFFF;
                float handleA = 0.0f, handleB = 0.0f;
                if (line >> handleA >> handleB) {
                    s.handleA = std::max(0.0f, handleA);
                    s.handleB = std::max(0.0f, handleB);
                }
                int bridge = 0;
                std::string deck, pillar;
                if (line >> bridge >> p.deckThickness >> p.pillarSpacing >> p.pillarWidth >> deck >> pillar) {
                    p.bridge = bridge != 0;
                    if (!Untoken(deck).empty()) p.deckTexture = Untoken(deck);
                    if (!Untoken(pillar).empty()) p.pillarTexture = Untoken(pillar);
                    int keep = 0;
                    if (line >> keep) p.keepGround = keep != 0;
                    int bankMode = 0;
                    if (line >> bankMode >> p.bankMax >> p.designSpeed >> p.bankAngle) p.bankMode = std::clamp(bankMode, 0, 2);
                    std::string medianTexture, wallModel;
                    int walkLeft = 1, walkRight = 1;
                    if (line >> p.medianType >> p.medianWidth >> p.medianHeight >> medianTexture >> walkLeft >>
                        walkRight >> p.wallStyle >> wallModel >> p.wallModelSpacing >> p.wallModelTurn) {
                        p.medianType = std::clamp(p.medianType, 0, 4);
                        p.medianTexture = Untoken(medianTexture);
                        p.sidewalkLeft = walkLeft != 0;
                        p.sidewalkRight = walkRight != 0;
                        p.wallStyle = std::clamp(p.wallStyle, 0, 3);
                        p.wallModel = Untoken(wallModel);
                        int traffic = 1, gps = 1;
                        if (line >> traffic >> gps >> p.speedLimit) {
                            p.traffic = traffic != 0;
                            p.gps = gps != 0;
                            int pillars = 0;
                            if (line >> pillars) p.pillarCount = std::clamp(pillars, 0, 16);
                            std::string pillarModel;
                            if (line >> pillarModel >> p.pillarModelTurn) p.pillarModel = Untoken(pillarModel);
                            int setA = 0, setB = 0;
                            if (line >> setA >> s.liftA >> setB >> s.liftB) {
                                s.liftSetA = setA != 0;
                                s.liftSetB = setB != 0;
                                float taperLength = 0.0f;
                                if (line >> taperLength) p.taperLength = std::clamp(taperLength, 5.0f, 500.0f);
                                float shift = 0.0f;
                                if (line >> shift) s.shift = std::clamp(shift, -50.0f, 50.0f);
                                float slopeA = 0, slopeB = 0;
                                if (line >> slopeA >> slopeB) {
                                    if (std::isfinite(slopeA) && std::isfinite(slopeB)) {
                                        p.tieSlopeA = std::clamp(slopeA, -0.25f, 0.25f);
                                        p.tieSlopeB = std::clamp(slopeB, -0.25f, 0.25f);
                                    }
                                    int tunnel = 0, deckStyle = 0;
                                    float clearance = 0.0f;
                                    std::string roof;
                                    if (line >> tunnel >> clearance >> roof >> deckStyle && std::isfinite(clearance)) {
                                        p.tunnelStyle = std::clamp(tunnel, 0, 2);
                                        p.tunnelClearance = std::clamp(clearance, 3.5f, 30.0f);
                                        if (!Untoken(roof).empty()) p.tunnelRoofTexture = Untoken(roof);
                                        p.deckStyle = std::clamp(deckStyle, 0, 1);
                                        int hasA = 0, hasB = 0;
                                        float directionA = 0, directionB = 0;
                                        if (line >> hasA >> directionA >> hasB >> directionB) {
                                            if (hasA && std::isfinite(directionA)) s.directionA = std::remainder(directionA, 360.0f);
                                            if (hasB && std::isfinite(directionB)) s.directionB = std::remainder(directionB, 360.0f);
                                            float widthA = 0.0f, widthB = 0.0f;
                                            int race = 0;
                                            if (line >> widthA >> widthB >> race) {
                                                if (widthA > 0.0f && std::isfinite(widthA)) s.widthA = std::clamp(widthA, 1.0f, 160.0f);
                                                if (widthB > 0.0f && std::isfinite(widthB)) s.widthB = std::clamp(widthB, 1.0f, 160.0f);
                                                s.raceTraffic = race != 0;
                                                int routeOnly = 0;
                                                if (line >> routeOnly) s.routeOnly = routeOnly != 0;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            } else {
                // Version 1: no street lights, the default light.
                p.poleModel.clear();
                p.poleSpacing = defaults.poleSpacing;
                p.poleSides = defaults.poleSides;
                p.poleInset = defaults.poleInset;
                p.poleTurn = defaults.poleTurn;
                p.lampRadius = defaults.lampRadius;
                p.lampStrength = defaults.lampStrength;
            }
            p.laneCentre = Untoken(centre);
            p.laneInner = Untoken(inner);
            p.sidewalkTexture = Untoken(walk);
            p.wallTexture = Untoken(wall);
            p.SetWallStyle(p.wallStyle);
            p.wallLeft = left != 0;
            p.wallRight = right != 0;
            segments_.push_back(s);
            highest = std::max(highest, s.id);
        }
    }
    // Drop segments whose nodes are gone.
    segments_.erase(std::remove_if(segments_.begin(), segments_.end(),
                                   [&](const Segment& s) { return !FindNode(s.a) || !FindNode(s.b); }),
                    segments_.end());
    // Older node-wide lane edits could copy a ramp's narrow section into both
    // mainline roads. Migrate only that identifiable inherited override, while
    // retaining explicit endpoint sections which differ from the node value.
    for(auto& node:nodes_)if(HighwayJunction(node.id)&&node.roadWidth&&node.lanesForward&&node.lanesBackward) {
        const auto arms=SegmentsAt(node.id);
        if(std::any_of(arms.begin(),arms.end(),[&](u32 id){return FindSegment(id)->ArmAt(node.id)!=BranchArm::None;}))continue;
        const int total=*node.lanesForward+*node.lanesBackward;
        for(auto id:SegmentsAt(node.id))if(auto* s=FindSegment(id)) {
            const bool end=s->b==node.id;auto& width=end ? s->widthB : s->widthA;
            if(s->profile.Lanes()>total&&width&&std::abs(*width-*node.roadWidth)<.001f&&s->Forward(end)+s->Backward(end)==total) {
                width.reset();(end ? s->forwardB : s->forwardA).reset();(end ? s->backwardB : s->backwardA).reset();
            }
        }
        node.roadWidth.reset();node.lanesForward.reset();node.lanesBackward.reset();
    }
    nextId_ = highest + 1;
    dirty_ = true;
    LOG_INFO("roads: %zu nodes, %zu segments read from %S", nodes_.size(), segments_.size(), path.c_str());
    return true;
}

// ---------------------------------------------------------------------------

void ApplyLighting(std::vector<MeshPiece>& pieces, const std::vector<Pole>& poles, u32 ambient,
                   const Network::LightSources* sources) {
    RoadProfile profile;
    profile.ambient = ambient;
    LightPieces(pieces, poles, [&](const MeshPiece&) { return &profile; }, sources);
}

void RoadField::Build(const Network& network, const std::function<bool(const Segment&)>& include) {
    samples_.clear();
    cells_.clear();
    widest_ = 0.0f;
    Aabb box;
    for (const Segment& segment : network.Segments()) {
        if (segment.routeOnly || (include && !include(segment))) continue;
        const Curve curve = network.CurveOf(segment);
        const float span = Length(curve.p3 - curve.p0) + Length(curve.p1 - curve.p0) + Length(curve.p2 - curve.p3);
        const int steps = std::clamp((int)std::ceil(span / 1.5f), 2, 2000);
        float maxBank=segment.profile.bankMode==2 ? std::fabs(segment.profile.bankAngle) :
                      segment.profile.bankMode==1 ? segment.profile.bankMax : 0.f;
        for (u32 id:{segment.a,segment.b}) if (const auto* node=network.FindNode(id))
            if (node->bank) maxBank=std::max(maxBank,std::fabs(*node->bank));
        Vec3 previous = curve.At(0.0f);
        for (int i = 1; i <= steps; ++i) {
            const float t = float(i) / steps;
            const Vec3 p = curve.At(t);
            const float walk = std::max(segment.WalkAt(float(i-1)/steps),segment.WalkAt(t));
            Sample sample{previous, p, segment.WidthAt(float(i - 1) / steps) * 0.5f + walk,
                           segment.WidthAt(t) * 0.5f + walk};
            if (maxBank>0) {
                const float tilt = std::sin(Radians(std::clamp(maxBank,0.f,45.f)));
                sample.a.z -= sample.halfA * tilt;
                sample.b.z -= sample.halfB * tilt;
            }
            samples_.push_back(sample);
            box.Add(previous);
            box.Add(p);
            previous = p;
        }
        widest_ = std::max(widest_, std::max(segment.WidthAt(0.0f), segment.WidthAt(1.0f)) * 0.5f +
                                   segment.profile.sidewalkWidth);
    }
    // Junctions: the node itself, as wide as its widest road.
    for (const Node& node : network.Nodes()) {
        const std::vector<u32> around = network.SegmentsAt(node.id);
        if (around.size() < 3) continue;
        float half = 0.0f;
        int connections = 0;
        for (u32 id : around) {
            const Segment& segment = *network.FindSegment(id);
            if (segment.routeOnly || (include && !include(segment))) continue;
            ++connections;
            half = std::max(half, segment.WidthAt(segment.a == node.id ? 0.0f : 1.0f) * 0.5f +
                                  segment.profile.sidewalkWidth);
        }
        if (connections < 3) continue;
        samples_.push_back({node.position, node.position, half * 1.4f, half * 1.4f});
    }
    if (samples_.empty()) return;
    minX_ = box.min.x - 1.0f;
    minY_ = box.min.y - 1.0f;
    columns_ = std::max(1, (int)std::ceil((box.max.x - minX_ + 1.0f) / cellSize_));
    rows_ = std::max(1, (int)std::ceil((box.max.y - minY_ + 1.0f) / cellSize_));
    cells_.assign((size_t)columns_ * rows_, {});
    for (u32 i = 0; i < samples_.size(); ++i) {
        const Sample& s = samples_[i];
        const int x0 = std::clamp((int)((std::min(s.a.x, s.b.x) - minX_) / cellSize_), 0, columns_ - 1);
        const int x1 = std::clamp((int)((std::max(s.a.x, s.b.x) - minX_) / cellSize_), 0, columns_ - 1);
        const int y0 = std::clamp((int)((std::min(s.a.y, s.b.y) - minY_) / cellSize_), 0, rows_ - 1);
        const int y1 = std::clamp((int)((std::max(s.a.y, s.b.y) - minY_) / cellSize_), 0, rows_ - 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) cells_[(size_t)y * columns_ + x].push_back(i);
    }
}

bool RoadField::Query(float x, float y, float reach, float& height, float& outside) const {
    if (samples_.empty()) return false;
    const float look = reach + widest_ * 1.4f;
    const int x0 = std::clamp((int)((x - look - minX_) / cellSize_), 0, columns_ - 1);
    const int x1 = std::clamp((int)((x + look - minX_) / cellSize_), 0, columns_ - 1);
    const int y0 = std::clamp((int)((y - look - minY_) / cellSize_), 0, rows_ - 1);
    const int y1 = std::clamp((int)((y + look - minY_) / cellSize_), 0, rows_ - 1);
    if (x + look < minX_ || y + look < minY_ || x - look > minX_ + columns_ * cellSize_ ||
        y - look > minY_ + rows_ * cellSize_)
        return false;
    bool found = false;
    float best = reach;
    for (int cy = y0; cy <= y1; ++cy)
        for (int cx = x0; cx <= x1; ++cx)
            for (u32 index : cells_[(size_t)cy * columns_ + cx]) {
                const Sample& s = samples_[index];
                const float dx = s.b.x - s.a.x, dy = s.b.y - s.a.y;
                const float length2 = dx * dx + dy * dy;
                float t = length2 > 1e-8f ? ((x - s.a.x) * dx + (y - s.a.y) * dy) / length2 : 0.0f;
                t = std::clamp(t, 0.0f, 1.0f);
                const float px = s.a.x + dx * t, py = s.a.y + dy * t;
                const float half = s.halfA + (s.halfB - s.halfA) * t;
                const float d = std::sqrt((x - px) * (x - px) + (y - py) * (y - py)) - half;
                if (d < best) {
                    best = d;
                    height = s.a.z + (s.b.z - s.a.z) * t;
                    found = true;
                }
            }
    outside = best;
    return found;
}

} // namespace roads
