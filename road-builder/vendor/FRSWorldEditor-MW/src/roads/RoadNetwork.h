#pragma once
#include <map>

#include <optional>

#include <array>

#include "core/Math.h"
#include "core/Types.h"
#include "roads/GameCut.h"

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

// Procedural roads: a graph of nodes joined by Bezier segments.
//
// The editor keeps roads as this description, never as a mesh: a segment is
// two nodes and a cross-section (lanes, sidewalks, walls, the game textures
// each part is painted with), and the geometry is generated from it whenever
// something changes. Where three or more segments meet at a node, the node is
// a junction: the roads are pulled back from it and the gap filled with a
// surface whose corners are rounded between neighbouring roads.
//
// Nothing here is the game's. Baking (roads/RoadBake.h) turns the generated
// mesh into models of the game's own kind, in the sections it stands over.
namespace roads {

// What a segment looks like across its width.
struct RoadProfile {
    // Lanes in the segment's own direction (node a to node b), on the right of
    // the centre line, and against it, on the left.
    int   lanesForward  = 1;
    int   lanesBackward = 1;
    float laneWidth     = 4.0f;

    // The game's lane textures carry their marking on the left edge: the
    // lane beside the centre line is painted with `laneCentre` (a solid
    // yellow line), every other lane with `laneInner` (a dashed white one).
    std::string laneCentre = "RDP_LANEA_YS_AA_KT";
    std::string laneInner  = "RDP_LANEB_WD_AA_KT";
    float textureLength    = 32.0f;   // road length one repeat of a lane texture covers

    // Raised sidewalks on either edge; width 0 leaves them out.
    float sidewalkWidth   = 0.0f;
    float sidewalkHeight  = 0.2f;
    std::string sidewalkTexture = "ARC_SIDEWALK_E";
    bool sideRoad = false;
    u8 sidewalkSurface = 0x10;
    float WalkInnerHeight() const { return sideRoad ? 0.f : sidewalkHeight; }
    void SetSideRoad(bool enabled) {
        sideRoad = enabled;
        sidewalkHeight = enabled ? std::min(0.f, sidewalkHeight) : std::max(0.f, sidewalkHeight);
    }
    int sidewalkQuarterTurns = 0;

    // Walls along the outer edges.
    bool  wallLeft  = false;
    bool  wallRight = false;
    float wallHeight = 1.2f;
    float wallThickness = 0.0f; // extrusion away from the carriageway (metres)
    int wallQuarterTurns = 0, roofQuarterTurns = 0;
    int pillarShape = 0; // square, circular, octagonal
    float pillarLength = 0.0f; // zero follows the ground
    bool guideSign=false, guideLeft=false;
    float guideFraction=.5f;
    int guideBadge=1;
    std::string guideText,guideNumber;
    std::string centrePostModel;
    float centrePostSpacing = 8.0f;
    std::string wallTexture = "ARC_BARRIERTYPEFWY_WH";
    float wallTextureLength = 8.0f;

    // Street lights: a game model stood along the road every `poleSpacing`,
    // on the right, the left, both sides or alternating. Empty: none.
    std::string poleModel;
    float poleSpacing = 30.0f;
    int   poleSides   = 0;        // 0 right, 1 left, 2 both, 3 alternating, 4 on the median
    float poleInset   = 0.8f;     // in from the outer edge (on the sidewalk), or out from the road edge
    float poleTurn    = 0.0f;     // degrees added to the pole's heading, which faces the road

    // The light baked into the vertex colours, worked out from the poles the
    // way the game's own roads are lit: a dim night ambient everywhere and a
    // pool of light under each lamp. The game draws texture x colour x 2.
    u32   ambient      = 0x383C42;   // RRGGBB
    u32   lampColor    = 0xFFD9A0;   // RRGGBB, at full strength
    float lampRadius   = 14.0f;
    float lampStrength = 1.0f;
    float lampHeight=7, lampReach=2;
    bool tunnelLights=false;
    std::string tunnelLightModel;
    float tunnelLightSpacing=12,tunnelLightOffset=0,tunnelLightDrop=.25f;
    float tunnelLightTurn=0,tunnelLightPitch=0,tunnelLightRoll=0;

    // A bridge: the road stands on a deck of its own thickness, held up by
    // pillars every `pillarSpacing` down to the ground (0 for none), and the
    // ground is not fitted under it.
    bool  bridge = false;
    float deckThickness = 1.2f;
    int   deckStyle = 0;           // 0 vertical fascia, 1 chamfered soffit
    bool pillarsEnabled = true;
    float pillarSpacing = 24.0f;
    void SetPillarsEnabled(bool enabled) {
        pillarsEnabled = enabled;
        if (enabled && pillarSpacing < 2.f) pillarSpacing = 24.f;
    }
    float pillarWidth   = 1.8f;
    int   pillarCount   = 0;      // side by side at each spacing; 0 picks by the deck's width
    // A game model for the pillars instead of the square column: stood with
    // its top under the deck, turned along the road, and when it is shorter
    // than the drop the column carries on below it to the ground.
    std::string pillarModel;
    float pillarModelTurn = 0.0f;

    // Where this road meets one with fewer lanes at a node, its extra lanes
    // narrow away to nothing over this length before the node (a taper).
    float taperLength = 60.0f;
    std::string deckTexture   = "ARC_CONCRETE_LIGHT2";
    std::string pillarTexture = "ARC_PILLARCONCRETE";

    int   tunnelStyle = 0;         // 0 open road, 1 box, 2 chamfered corners
    float tunnelClearance = 6.0f;
    std::string tunnelRoofTexture = "ARC_CONCRETE_LIGHT2";

    // Leave the game's ground alone beside this road: set on the stretches
    // that stand in for one of the game's own roads, whose surroundings are
    // already right.
    bool keepGround = false;

    // Banking: the road tilted into its curves. Auto works the angle out of
    // the curve's radius and the speed it is built for, tan = v^2 / (g r),
    // never past `bankMax`; fixed holds `bankAngle` (positive: the right
    // edge up). Either way it eases to flat where the road meets a junction
    // or ends, so the junction stays level.
    int   bankMode = 0;            // 0 off, 1 auto, 2 fixed
    float bankMax = 10.0f;         // degrees
    float designSpeed = 120.0f;    // km/h
    float bankAngle = 6.0f;        // degrees, fixed mode
    // Optional tie-in slope at each end (rise per metre to the right).
    // Fades to the regular road cross section over the adjoining 10 m.
    float tieSlopeA = 0.0f, tieSlopeB = 0.0f;

    // A median between the two directions: 0 none, 1 painted stripes, 2 a
    // raised concrete island, 3 a raised grass one, 4 a concrete barrier.
    int   medianType = 0;
    float medianWidth = 2.0f;
    float medianHeight = 0.2f;     // raised kinds; a barrier's height
    int medianQuarterTurns = 0;
    std::string medianTexture;     // empty: the kind's own

    // Sidewalks on each side, for roads whose inner side has none -- the two
    // halves of a split highway.
    bool sidewalkLeft = true, sidewalkRight = true;

    // How a wall is built: 0 flat, 1 a steel guardrail, 2 a game model
    // repeated along the edge every `wallModelSpacing`, turned to follow it.
    int   wallStyle = 0;         // 3 collision only, with finite wallHeight
    void SetWallStyle(int style) {
        wallStyle=std::clamp(style,0,3);
        if(wallStyle==3)wallTexture.clear();
    }
    std::string wallModel;
    float wallModelSpacing = 4.0f;
    float wallModelTurn = 0.0f;

    // Traffic and the GPS: whether the game's traffic drives this road, whether
    // the player's GPS (and the racers) may route over it, and the speed the
    // traffic keeps on its straights. Written into the game's road graph at
    // every bake, joined to the game's own roads automatically.
    bool  traffic = true;
    bool  gps = true;
    float speedLimit = 60.0f;      // km/h

    int   Lanes() const { return lanesForward + lanesBackward; }
    float MedianWidth() const { return medianType ? medianWidth : 0.0f; }
    float HalfRoad() const { return Lanes() * laneWidth * 0.5f + MedianWidth() * 0.5f; }
    float HalfWidth() const { return HalfRoad() + sidewalkWidth; }
    // Across the road, from its left edge: where the median starts.
    float MedianLeft() const { return -HalfRoad() + lanesBackward * laneWidth; }
    std::string MedianTexture() const {
        if (!medianTexture.empty()) return medianTexture;
        switch (medianType) {
            case 1:  return "RDP_ROADSTRIP_MC";
            case 3:  return "ARC_SIDEWALKGRASS1";
            case 4:  return "ARC_BARRIERTYPEFWY_WH";
            default: return "ARC_CONCRETE_LIGHT2";
        }
    }
    bool  Walk(int side) const { return sidewalkWidth > 0.01f && (side < 0 ? sidewalkLeft : sidewalkRight); }
    bool  Wall(int side) const { return side < 0 ? wallLeft : wallRight; }
    // The outer edge on one side, sidewalk included.
    float Edge(int side) const { return HalfRoad() + (Walk(side) ? sidewalkWidth : 0.0f); }
};

// A street light as generated: the model and where it stands, and the lamp
// it lights the road with.
struct Pole {
    std::string model;
    Vec3  position;
    float heading = 0.0f;     // degrees
    float pitch=0,roll=0;
    u32   segment = 0;
    bool movable=false;
    bool trafficSignal=false;
    Vec3  lamp;               // where the light comes from
    u32   color = 0;
    float radius = 0.0f;
    float strength = 0.0f;
};

struct Node {
    u32  id = 0;
    Vec3 position;
    // A node joining two segments turns its curve smoothly through itself; a
    // heading set by hand (R in the viewport) fixes the direction instead.
    bool  hasHeading = false;
    float heading = 0.0f;    // degrees, 0 = +X, counter-clockwise
    // At a junction: a pedestrian crossing painted across the end of every
    // road that meets here.
    bool  crosswalks = false;
    // Stands at a fixed place beside another node and turns with it: the
    // ends of the two halves of a split highway, kept on the road they leave.
    u32   follow = 0;
    float followOffset = 0.0f;     // to the right of the followed node's heading
    bool hasPitch = false;
    float pitch = 0.0f;           // tangent elevation in degrees along heading
    // An endpoint override, independent of either neighbouring road's profile.
    std::optional<float> bank;
    float bankHeading = 0.0f;     // reference direction when heading is automatic
    bool branchMouth = false;
    std::optional<float> roadWidth, medianWidth;
    std::optional<float> walkWidth, tunnelHeight;
    std::optional<int> lanesForward, lanesBackward;
    float laneHeading=0;
    int junctionStyle=0; // 0 automatic, 1 street intersection, 2 highway fork
    float junctionLength=60;
    float junctionExtraWidth=0; // ZL authoring radius added to the FRS junction trim.
    bool expansionJoint=false;
    int signalMode=0; // 0 none, 1 native movable prop, 2 fixed outside the road
    bool stopLine=false, turnArrows=false;
    float stopSetback=1.0f;
    int dividerStyle=0; // existing markings, solid, dashed
};

// The game's crossing paint, and how much road it covers.
constexpr const char* kCrosswalkTexture = "RDP_INTERSECT_AA_WH";
constexpr float kCrosswalkDepth = 4.0f;
constexpr float kCrosswalkTile = 3.0f;     // across the road, one repeat of the stripes

enum class BranchArm { None, Approach, Through, Ramp, MergeRamp };
struct BranchOptions {
    bool forward = true, backward = false, mergeLane = false;
    // Selected travel direction (forward if both sides): enter the main road, or leave it.
    bool entrance = true;
    float length = 120.f, taper = 30.f;
};

struct Segment {
    u32 id = 0;
    u32 a = 0, b = 0;        // node ids
    RoadProfile profile;
    // How far the curve's handles reach from each end; 0 is automatic (a
    // third of the way). Their direction is the node's heading.
    float handleA = 0.0f, handleB = 0.0f;
    // A manually rotated handle points from its endpoint into the curve.
    std::optional<float> directionA, directionB;
    std::optional<float> widthA, widthB;
    std::optional<float> medianA, medianB;
    std::optional<float> walkA, walkB, heightA, heightB;
    std::optional<int> forwardA, forwardB, backwardA, backwardB;
    // Per incoming lane, from the median outwards, at A and B. Zero uses the connected exits.
    std::array<std::array<int,7>,2> laneTurns{};
    std::array<std::optional<bool>,2> approachCrosswalk, approachStopLine;
    bool raceTraffic = false;
    bool routeOnly = false;
    float WidthAt(float t) const {
        const float start=widthA.value_or((Forward(false)+Backward(false))*profile.laneWidth+medianA.value_or(profile.MedianWidth()));
        const float end=widthB.value_or((Forward(true)+Backward(true))*profile.laneWidth+medianB.value_or(profile.MedianWidth()));
        return start+(end-start)*Blend(t);
    }
    static float Blend(float t) { t=std::clamp(t,0.f,1.f);return t*t*(3-2*t); }
    float MedianAt(float t) const {
        const float a=medianA.value_or(profile.MedianWidth()),b=medianB.value_or(profile.MedianWidth());
        return std::clamp(a+(b-a)*Blend(t),0.f,std::max(0.f,WidthAt(t)-.5f));
    }
    int Forward(bool b) const {return (b ? forwardB : forwardA).value_or(profile.lanesForward);}
    int Backward(bool b) const {return (b ? backwardB : backwardA).value_or(profile.lanesBackward);}
    int MaxForward() const {return std::max(Forward(false),Forward(true));}
    int MaxBackward() const {return std::max(Backward(false),Backward(true));}
    float LaneWidthAt(float t) const {
        const float count=Forward(false)+Backward(false)+(Forward(true)+Backward(true)-Forward(false)-Backward(false))*Blend(t);
        return (WidthAt(t)-MedianAt(t))/std::max(1.f,count);
    }
    float LaneSlotWidthAt(int lane,float t) const {
        const bool forward=lane>=MaxBackward();const int ordinal=forward ? lane-MaxBackward() : MaxBackward()-1-lane;
        const int a=forward ? Forward(false) : Backward(false),b=forward ? Forward(true) : Backward(true);
        const float x=ordinal<a ? 1.f : 0.f,y=ordinal<b ? 1.f : 0.f;
        return LaneWidthAt(t)*(x+(y-x)*Blend(t));
    }
    float LaneCentreAt(int lane,float t) const {
        float x=-WidthAt(t)*.5f;for(int i=0;i<lane;++i)x+=LaneSlotWidthAt(i,t);
        return x+LaneSlotWidthAt(lane,t)*.5f+(lane>=MaxBackward() ? MedianAt(t) : 0.f);
    }
    RoadProfile MeshProfile() const {
        auto p=profile;
        p.lanesForward=MaxForward();p.lanesBackward=MaxBackward();
        p.medianWidth=std::max({p.MedianWidth(),medianA.value_or(0),medianB.value_or(0)});
        if(p.medianWidth>0 && !p.medianType)p.medianType=1;
        p.sidewalkWidth=std::max({p.sidewalkWidth,walkA.value_or(0),walkB.value_or(0)});
        return p;
    }
    float WalkAt(float t) const {const float a=walkA.value_or(profile.sidewalkWidth),b=walkB.value_or(profile.sidewalkWidth);return a+(b-a)*Blend(t);}
    float HeightAt(float t) const {const float a=heightA.value_or(profile.tunnelClearance),b=heightB.value_or(profile.tunnelClearance);return a+(b-a)*Blend(t);}
    // How high each handle stands over its node, when set by hand (the
    // gizmo's Z): the road leaves the node climbing or falling that way, for
    // ramps. Unset, the road rises evenly from one end to the other.
    bool  liftSetA = false, liftSetB = false;
    float liftA = 0.0f, liftB = 0.0f;
    // The whole cross-section moved off the curve, to the right of the way
    // the road was drawn: a lane gained or dropped on one side keeps the
    // other side's edge in line with the road before it.
    float shift = 0.0f;
    std::optional<float> shiftB;
    float ShiftAt(float t) const { return shift + (shiftB.value_or(shift) - shift) * Blend(t); }
    std::array<BranchArm,2> branchArms{};
    // A graph fork shares one traffic node; each ramp starts on its own outer lane.
    std::array<Vec3,2> branchAnchor{};
    BranchArm ArmAt(u32 node) const { return branchArms[b == node]; }
};

// The cubic Bezier a segment follows.
struct Curve {
    Vec3 p0, p1, p2, p3;
    Vec3 At(float t) const;
    Vec3 Tangent(float t) const;   // not normalised
    Vec3 Second(float t) const;    // the second derivative
};

struct TrafficLane {
    u32 segment, from, to;
    int lane;
    std::vector<Vec3> points;
};

// One vertex of generated geometry: world position, normal, texture
// coordinate (Direct3D's V direction) and colour.
struct MeshVertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    u32  color = 0xFF808080u;
};

// Triangles that share a texture.
struct MeshGroup {
    std::string texture;
    std::vector<MeshVertex> vertices;
    std::vector<u32> indices;      // counter-clockwise seen from the front
};

// What a car drives on and bumps into, in shapes the collision editor makes
// polygons of (io/CollisionEdit.h). Surfaces are the game's surface table
// indices: 0x01 road, 0x10 sidewalk, 0x14 solid wall.
constexpr u8 kSurfaceRoad = 0x01;
constexpr u8 kSurfaceSidewalk = 0x10;
constexpr u8 kSurfaceGrass = 0x0F;
constexpr u8 kSurfaceWall = 0x14;

struct CollisionStrip {
    std::vector<Vec3> left, right;
    u8 surface = kSurfaceRoad;
    bool namedSurface = false; // carry an authored sidewalk material into the mounted WMC
};
struct CollisionArea  { std::vector<Vec3> outline; u8 surface = kSurfaceRoad; };
struct CollisionWall {
    std::vector<Vec3> points;
    bool  barrier = true;      // unbounded height; false: a kerb of `height`
    float height = 0.0f;
    u8    surface = kSurfaceWall;
};

// A piece of road that becomes one model when baked: a stretch of a segment
// or a junction. Kept short so each lands in the section it stands over.
struct MeshPiece {
    std::string name;              // ROAD_S<segment>_<n> or ROAD_J<node>
    u32 segment = 0;               // owner (0 for a junction)
    u32 node = 0;
    std::vector<MeshGroup> groups;
    std::vector<CollisionStrip> strips;
    std::vector<CollisionArea> areas;
    std::vector<CollisionWall> walls;
    std::vector<std::array<Vec3, 3>> overhead;

    u32 dirtArea=0; // editable area owning this floor or boundary wall
    MeshGroup& Group(const std::string& texture);
    size_t VertexCount() const;
    Aabb Bounds() const;
};

struct DirtKnot { float t=.5f; Vec3 offset{}; };
struct DirtSide {
    u32 road=0;
    int side=1;
    float from=0, to=1;
    Vec3 bend{}; // original quadratic, retained exactly for existing areas
    std::vector<DirtKnot> knots{{.5f,{}}};
    bool edgeWall=false, linkWall=false;
    Vec3 Offset(float t) const;
};
struct DirtArea {
    u32 id=0;
    std::vector<DirtSide> sides;
    std::string texture="TRN_DIRT_PATH_01_D";
    u8 surface=0x08;
    float wallHeight=1.2f,wallThickness=.3f;
    std::string wallTexture="ARC_CONCRETE_WALL_05_D";
};
struct DirtPick { u32 road; int side; float t; };
struct DirtBoundary {
    std::vector<std::vector<Vec3>> edges, links;
    std::vector<std::vector<float>> linkParameters;
    std::vector<Vec3> outline;
    std::vector<std::array<u32,3>> triangles;
    bool closed=false;
};
struct RoadEdgePoint { float t; Vec3 point; };

struct CollisionLine {
    u32 id=0, road=0; // road=0: manually placed straight-line vertices
    int side=1;
    float height=3, offset=0, snapDistance=2;
    bool snapObjects=true;
    std::vector<Vec3> points;
    std::vector<float> shifts; // resolved model joins, retained for headless export
};

// Nearest upward-facing rendered road/sidewalk surface, before model baking.
bool PickRoadSurface(const std::vector<MeshPiece>& pieces,const Ray& ray,float& distance);

class Network {
public:
    void Clear() {
        nodes_.clear(); segments_.clear(); cuts_.clear(); gameJunctions_.clear(); faceJunctions_.clear(); collisionLines_.clear(); dirtAreas_.clear();
        nextId_ = 1; SetDirty();
    }

    const std::vector<Node>& Nodes() const { return nodes_; }
    const std::vector<Segment>& Segments() const { return segments_; }
    const std::vector<CollisionLine>& CollisionLines() const { return collisionLines_; }
    std::vector<RoadEdgePoint> DirtRoadEdge(const Segment& road,int side) const;
    std::vector<DirtSide> DirtSelection(const std::vector<DirtPick>& picks) const;
    DirtBoundary DirtShape(const DirtArea& area) const;
    const std::vector<DirtArea>& DirtAreas() const { return dirtAreas_; }
    u32 StoreDirtArea(DirtArea area);
    void RemoveDirtArea(u32 id);
    u32 AddCollisionLine(CollisionLine line);
    CollisionLine* FindCollisionLine(u32 id);
    void RemoveCollisionLine(u32 id);
    std::vector<Vec3> CollisionLinePoints(const CollisionLine& line, bool joined=true) const;
    using WallQuery=std::function<bool(const Vec3& foot,const Vec3& direction,float reach,float height,float& distance)>;
    void ResolveCollisionLines(const WallQuery& query);
    std::vector<TrafficLane> TrafficLanes(bool race) const;

    const Node* FindNode(u32 id) const;
    Node* FindNode(u32 id);
    const Segment* FindSegment(u32 id) const;
    Segment* FindSegment(u32 id);
    int NodeIndex(u32 id) const;
    int SegmentIndex(u32 id) const;

    u32 AddNode(const Vec3& position);
    // Null when either node is missing, they are the same, or already joined.
    Segment* AddSegment(u32 a, u32 b, const RoadProfile& profile);
    void SetNodePitch(u32 node, float degrees);
    void SetNodeBank(u32 node, float degrees, float heading);
    std::optional<float> NodeBankAt(const Segment& segment, u32 node) const;
    float BankAt(const Segment& segment, float t) const; // degrees along a -> b
    void SetNodeWidth(u32 node, std::optional<float> width, bool median=false,u32 road=0);
    void SetNodeStructure(u32 node, std::optional<float> value, bool tunnel=false,u32 road=0);
    void SetNodeLanes(u32 node,std::optional<int> forward,std::optional<int> backward,float heading,u32 road=0);
    bool HighwayJunction(u32 node) const;
    // The reference road defines up (A to B) and the opposite direction.
    bool SplitBranchMouths(u32 hub);
    u32 CreateBranch(u32 node, u32 reference, const BranchOptions& options, std::wstring& error);
    bool BranchLaneAllows(u32 node, const Segment& incoming, int ordinal, const Segment& exit) const;
    size_t ConnectSplineCrossings(u32 onlyRoad=0);
    int TurnTo(u32 node,const Segment& incoming,const Segment& exit) const;
    int AvailableTurns(u32 node, const Segment& incoming) const;
    void SetW2cJunctions(bool enabled) { w2cJunctions_=enabled; }
    enum ProfileField : unsigned { LaneWidth=1, ForwardLanes=2, BackwardLanes=4,
        MedianWidth=8, WalkWidth=16, TunnelHeight=32, Bank=64, TieBankA=128, TieBankB=256 };
    // Propagate only edited geometry fields, never material-only changes.
    void SyncProfileToNodes(u32 segment, const RoadProfile& before, unsigned fields=0);
    // Height relaxes internal Z by 50%; selection boundaries and all XY stay fixed.
    size_t SmoothRoads(const std::set<u32>& segments,bool grade=true,bool bank=true,bool height=false);
    bool SetOneWay(u32 segment,bool forward);
    // Structure choices only: 0 none, 1 box/rectangular, 2 chamfered.
    // Numeric profiles and endpoint overrides are deliberately untouched.
    size_t SetStructures(const std::set<u32>& segments,std::optional<int> tunnel,std::optional<int> slab);
    bool EaseBankAt(const Segment& segment, u32 node) const;
    u32 ExtendEnd(u32 from, float distance);

    // Removes the node with its segments, and any node left with none.
    void RemoveNode(u32 id);

    // Puts every following node beside the node it follows. True when one moved.
    bool UpdateFollowers();

    // Stretches of the game's roads replaced by procedural ones, and the
    // boxes the junctions made into them take out.
    std::vector<GameCut> Cuts() const;
    void AddCut(const GameCut& cut) { cuts_.push_back(cut); SetDirty(); }

    // Junctions made into the game's own roads.
    const std::vector<GameJunction>& GameJunctions() const { return gameJunctions_; }
    // Takes out a junction made into a game road (the road stays the game's
    // there again), or a stretch cut out of one.
    void RemoveGameJunction(size_t index) {
        if (index < gameJunctions_.size()) gameJunctions_.erase(gameJunctions_.begin() + (ptrdiff_t)index);
        SetDirty();
    }
    void RemoveCut(size_t index) {
        if (index < cuts_.size()) cuts_.erase(cuts_.begin() + (ptrdiff_t)index);
        SetDirty();
    }
    const std::vector<GameCut>& StoredCuts() const { return cuts_; }

    // The junction whose mouth `node` is, or null.
    const GameJunction* FindGameJunction(u32 node) const {
        for (const GameJunction& j : gameJunctions_)
            if (j.node == node) return &j;
        return nullptr;
    }
    GameJunction* FindGameJunction(u32 node) {
        for (GameJunction& j : gameJunctions_)
            if (j.node == node) return &j;
        return nullptr;
    }
    void AddGameJunction(const GameJunction& junction) { gameJunctions_.push_back(junction); SetDirty(); }

    // Junctions made of the game's faces, chosen by hand (GameCut.h).
    const std::vector<FaceJunction>& FaceJunctions() const { return faceJunctions_; }
    void AddFaceJunction(const FaceJunction& junction) {
        faceJunctions_.erase(std::remove_if(faceJunctions_.begin(), faceJunctions_.end(),
                                            [&](const FaceJunction& j) { return j.node == junction.node; }),
                             faceJunctions_.end());
        faceJunctions_.push_back(junction);
        SetDirty();
    }
    void RemoveFaceJunction(size_t index) {
        if (index < faceJunctions_.size()) faceJunctions_.erase(faceJunctions_.begin() + (ptrdiff_t)index);
        SetDirty();
    }
    // The surface a face junction lays, for `j` as it would be now (the
    // preview); false when its node is not a road's end.
    bool BuildFaceJunctionPiece(const FaceJunction& j, MeshPiece& piece) const;
    // Which way a road's end at `node` points: from the road into what it
    // meets. False when no road ends there.
    bool EndDirection(u32 node, Vec3& into, const Segment*& segment) const;
    // The new road's width at a junction: (half kerb to kerb, sidewalk).
    void MouthOf(const GameJunction& junction, float& half, float& walk) const;

    // Where the light comes from besides the network's own street lights:
    // `sample` reads the light the game baked into its own ground under a
    // point -- its street lights and signs, already in the vertex colours --
    // and `lamps` are the game's street lights, for ground with nothing of the
    // game's under it.
    struct LightSources {
        std::function<bool(const Vec3& point, u32& colour)> sample;
        std::vector<Pole> lamps;
    };
    void SetLightSources(std::shared_ptr<const LightSources> sources) { light_ = std::move(sources); SetDirty(); }
    const LightSources* Light() const { return light_.get(); }
    // Removes the segment, and either end left with nothing.
    void RemoveSegment(u32 id);
    std::set<u32> GroupNodes(const std::set<u32>& roads) const;
    Vec3 GroupCentre(const std::set<u32>& roads) const;
    void TransformGroup(const std::set<u32>& roads,Vec3 shift,float degrees);
    std::set<u32> DuplicateGroup(const std::set<u32>& roads,Vec3 shift);


    // Hands every segment of `from` to `into` and removes `from`. Segments
    // that would join a node to itself, or duplicate another, go.
    void MergeNodes(u32 from, u32 into);

    // Splits the segment at `t` with a new node, which it returns (0 on failure).
    u32 SplitSegment(u32 segment, float t);

    std::vector<u32> SegmentsAt(u32 node) const;

    // The curve of a segment, with tangents worked out from its neighbours.
    Curve CurveOf(const Segment& segment) const;
    // Fix the two Bezier handles to the chord, including its vertical component.
    void SetStraight(Segment& segment);

    // The nearest point on a segment to a point (horizontal distance): `t`
    // and the distance.
    bool NearestOnSegment(const Segment& segment, const Vec3& point, float& t, float& distance) const;

    // Generates every piece. Junction trims are worked out first, so a
    // segment's ends meet the junction surface exactly.
    // `poles`, when given, receives the street lights; the vertex colours are
    // lit by them either way.
    struct RoadFrame {
        Vec3 point, right;
        float extent, bank;
    };
    std::vector<MeshPiece> BuildMesh(std::vector<Pole>* poles = nullptr,
        std::map<u32, std::vector<RoadFrame>>* frames = nullptr) const;

    // Where the ground is under a point, for the pillars of bridges: the
    // highest ground below `top`. False when there is none.
    using GroundQuery = std::function<bool(float x, float y, float top, float& height)>;
    void SetGroundQuery(GroundQuery query) { ground_ = std::move(query); }
    using RoadObstruction=std::function<bool(const Aabb&)>;
    void SetPavedSurfaceQuery(RoadObstruction query) { pavedSurface_=std::move(query); }

    // A game model's bounds in its own space, for the pillars built of one.
    using FurnitureQuery = std::function<void(Pole&, bool streetLight)>;
    void SetFurnitureQuery(FurnitureQuery query) { furniture_ = std::move(query); }
    using ModelBounds = std::function<bool(const std::string& model, Vec3& min, Vec3& max)>;
    void SetModelBounds(ModelBounds query) { modelBounds_ = std::move(query); }

    // Save and load, as text.
    bool Save(const std::wstring& path) const;
    bool Load(const std::wstring& path);
    void ReplaceLayout(Network&& source);

    // Changes since the mesh was last built, and since the last bake.
    bool Dirty() const { return dirty_; }
    void SetDirty();
    void ClearDirty() { dirty_ = false; }
    u64  Revision() const { return revision_; }

private:
    std::vector<Node> nodes_;
    std::vector<Segment> segments_;
    std::vector<GameCut> cuts_;
    std::vector<GameJunction> gameJunctions_;
    std::vector<FaceJunction> faceJunctions_;
    std::vector<CollisionLine> collisionLines_;
    std::vector<DirtArea> dirtAreas_;
    GroundQuery ground_;
    RoadObstruction pavedSurface_;
    ModelBounds modelBounds_;
    FurnitureQuery furniture_;
    bool w2cJunctions_=false;
    std::shared_ptr<const LightSources> light_;
    u32 nextId_ = 1;
    bool dirty_ = true;
    u64 revision_ = 0;
};

// Lights `pieces` the way BuildMesh lights the roads: `ambient` (RRGGBB)
// everywhere, and the pool of every lamp in reach.
void ApplyLighting(std::vector<MeshPiece>& pieces, const std::vector<Pole>& poles, u32 ambient,
                   const Network::LightSources* sources = nullptr);

// Where the roads are, for ground that has to fit around them: the nearest
// road to a point, its height there and how far outside its edge the point
// is (negative inside). Built from the curves sampled every unit or so.
class RoadField {
public:
    // `include`, when given, picks the segments that count.
    void Build(const Network& network, const std::function<bool(const Segment&)>& include = nullptr);
    bool Empty() const { return samples_.empty(); }
    // False when no road is within `reach` of the edge.
    bool Query(float x, float y, float reach, float& height, float& outside) const;

private:
    struct Sample { Vec3 a, b; float halfA, halfB; };
    std::vector<Sample> samples_;
    std::vector<std::vector<u32>> cells_;
    float cellSize_ = 16.0f;
    float minX_ = 0, minY_ = 0;
    int   columns_ = 0, rows_ = 0;
    float widest_ = 0.0f;
};

} // namespace roads
