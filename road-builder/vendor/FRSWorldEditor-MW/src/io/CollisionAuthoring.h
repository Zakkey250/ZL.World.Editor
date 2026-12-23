// Geometry excerpt from FRS World Editor MW src/io/CollisionEdit.h. See NOTICE.txt.
#pragma once
#include "nfs/Collision.h"
namespace collision {
// --- making polygons ---------------------------------------------------------

// A triangle (3 corners) or a quad (4, perimeter order, convex in plan).
nfs::CollisionPolygon MakeGround(const Vec3* corners, int count, u8 surface);

// A barrier from `from` to `to`: blocks cars on its left-hand side only
// (looking from `from` towards `to`); AppendWall writes both directions.
nfs::CollisionPolygon MakeBarrier(const Vec3& from, const Vec3& to, u8 surface);

// A vertical wall standing from `bottom` up to `bottom + height` at each end
// (z of the two points is the foot). Stored as the game stores its kerbs and
// building sides: (from foot, from top, to top, to foot).
nfs::CollisionPolygon MakeVerticalWall(const Vec3& from, const Vec3& to, float height, u8 surface);

enum class WallKind {
    Barrier,     // unbounded height: nothing gets over it
    Vertical,    // real height: a car that flies high enough clears it
};

struct WallOptions {
    WallKind kind    = WallKind::Barrier;
    u8       surface = nfs::kSurfaceSolidWall;
    float    height  = 3.0f;     // vertical walls: above the points
    float    sink    = 0.5f;     // vertical walls: how far the foot goes below the points
    bool     bothSides = true;   // a twin facing the other way, so it blocks from either side
    float    maxPiece  = 8.0f;   // longer segments are cut into pieces of at most this
};

// A wall along a polyline of points on the ground: one piece per segment
// (cut up when long). Repeat the first point at the end for a closed loop.
void AppendWall(const std::vector<Vec3>& points, const WallOptions& options,
                std::vector<nfs::CollisionPolygon>& out);

// Ground over the area a closed outline encloses (points in order, either
// winding, no repeat of the first). Three points make a triangle, four that
// are convex in plan a quad, anything else is cut into triangles. False when
// the outline encloses nothing usable.
bool AppendGround(const std::vector<Vec3>& outline, u8 surface,
                  std::vector<nfs::CollisionPolygon>& out);

// A strip of ground between two edges with the same number of points --
// a road, `left[i]` and `right[i]` facing each other across it. One quad per
// step, cut in two where it is not convex in plan.
void AppendStrip(const std::vector<Vec3>& left, const std::vector<Vec3>& right, u8 surface,
                 std::vector<nfs::CollisionPolygon>& out);

}
