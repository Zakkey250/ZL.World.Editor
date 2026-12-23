// Geometry excerpt from FRS World Editor MW src/io/CollisionEdit.cpp. See NOTICE.txt.
#include "io/CollisionAuthoring.h"
#include <algorithm>
#include <cmath>

namespace collision {
namespace {
constexpr u8 kFlagVertical = 0x02;
constexpr u8 kFlagQuad     = 0x10;
constexpr u8 kFlagsBarrier = 0x16;   // every shipped barrier

double Cross2(const Vec3& o, const Vec3& a, const Vec3& b) {
    return (double)(a.x - o.x) * (b.y - o.y) - (double)(a.y - o.y) * (b.x - o.x);
}

double PlanArea(const std::vector<Vec3>& points) {
    double twice = 0.0;
    for (size_t i = 0; i < points.size(); ++i) {
        const Vec3& a = points[i];
        const Vec3& b = points[(i + 1) % points.size()];
        twice += (double)a.x * b.y - (double)b.x * a.y;
    }
    return twice * 0.5;
}

bool ConvexInPlan(const Vec3* p, int count) {
    int positive = 0, negative = 0;
    for (int i = 0; i < count; ++i) {
        const double turn = Cross2(p[i], p[(i + 1) % count], p[(i + 2) % count]);
        if (turn > 1e-6) ++positive;
        else if (turn < -1e-6) ++negative;
    }
    return !(positive && negative) && (positive + negative) >= 3;
}

bool SamePlan(const Vec3& a, const Vec3& b) {
    return std::fabs(a.x - b.x) < 0.0625f && std::fabs(a.y - b.y) < 0.0625f;
}

// Point in triangle, in plan, edges included.
bool InTriangle(float x, float y, const Vec3& a, const Vec3& b, const Vec3& c) {
    const double d1 = (double)(x - b.x) * (a.y - b.y) - (double)(a.x - b.x) * (y - b.y);
    const double d2 = (double)(x - c.x) * (b.y - c.y) - (double)(b.x - c.x) * (y - c.y);
    const double d3 = (double)(x - a.x) * (c.y - a.y) - (double)(c.x - a.x) * (y - a.y);
    const bool negative = d1 < -1e-6 || d2 < -1e-6 || d3 < -1e-6;
    const bool positive = d1 > 1e-6 || d2 > 1e-6 || d3 > 1e-6;
    return !(negative && positive);
}

void Finish(nfs::CollisionPolygon& polygon) {
    polygon.SyncFromAttributes();
}

} // namespace

// --- making polygons ---------------------------------------------------------

nfs::CollisionPolygon MakeGround(const Vec3* corners, int count, u8 surface) {
    nfs::CollisionPolygon polygon;
    count = std::clamp(count, 3, 4);
    polygon.quad = count == 4;
    std::vector<Vec3> outline(corners, corners + count);
    const double area = PlanArea(outline);
    const bool vertical = std::fabs(area) < 1e-3;
    // Ground faces up: counter-clockwise seen from above, as nine in ten of
    // the game's own are (the rest are ceilings and undersides). Stored the
    // other way round it faces down, and a car drives straight through it.
    if (!vertical && area < 0.0) std::reverse(outline.begin(), outline.end());
    for (int c = 0; c < 4; ++c) polygon.corners[c] = outline[(size_t)std::min(c, count - 1)];
    polygon.attributes[0] = 0;
    polygon.attributes[2] = surface;
    polygon.attributes[3] = (u8)((polygon.quad ? kFlagQuad : 0) | (vertical ? kFlagVertical : 0));
    Finish(polygon);
    return polygon;
}

nfs::CollisionPolygon MakeBarrier(const Vec3& from, const Vec3& to, u8 surface) {
    nfs::CollisionPolygon polygon;
    polygon.barrier = true;
    polygon.quad = true;
    polygon.corners[0] = polygon.corners[1] = Vec3{ from.x, from.y, 0.0f };
    polygon.corners[2] = polygon.corners[3] = Vec3{ to.x, to.y, 0.0f };
    polygon.attributes[0] = 0;
    polygon.attributes[2] = surface;
    polygon.attributes[3] = kFlagsBarrier;
    Finish(polygon);
    return polygon;
}

nfs::CollisionPolygon MakeVerticalWall(const Vec3& from, const Vec3& to, float height, u8 surface) {
    nfs::CollisionPolygon polygon;
    polygon.quad = true;
    polygon.corners[0] = from;
    polygon.corners[1] = Vec3{ from.x, from.y, from.z + height };
    polygon.corners[2] = Vec3{ to.x, to.y, to.z + height };
    polygon.corners[3] = to;
    polygon.attributes[0] = 0;
    polygon.attributes[2] = surface;
    polygon.attributes[3] = kFlagQuad | kFlagVertical;
    Finish(polygon);
    return polygon;
}

void AppendWall(const std::vector<Vec3>& points, const WallOptions& options,
                std::vector<nfs::CollisionPolygon>& out) {
    // A file height range of +/-127 around the polygon's middle.
    const float height = std::clamp(options.height, 0.25f, 100.0f);
    const float sink = std::clamp(options.sink, 0.0f, 20.0f);
    const float piece = std::max(1.0f, options.maxPiece);

    for (size_t i = 0; i + 1 < points.size(); ++i) {
        const Vec3 a = points[i], b = points[i + 1];
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        if (length < 0.25f) continue;
        const int pieces = std::max(1, (int)std::ceil(length / piece));
        for (int k = 0; k < pieces; ++k) {
            const float t0 = (float)k / pieces, t1 = (float)(k + 1) / pieces;
            const Vec3 p = a + (b - a) * t0, q = a + (b - a) * t1;
            if (options.kind == WallKind::Barrier) {
                out.push_back(MakeBarrier(p, q, options.surface));
                if (options.bothSides) out.push_back(MakeBarrier(q, p, options.surface));
            } else {
                const Vec3 footP{ p.x, p.y, p.z - sink }, footQ{ q.x, q.y, q.z - sink };
                out.push_back(MakeVerticalWall(footP, footQ, height + sink, options.surface));
                if (options.bothSides)
                    out.push_back(MakeVerticalWall(footQ, footP, height + sink, options.surface));
            }
        }
    }
}

bool AppendGround(const std::vector<Vec3>& outline, u8 surface,
                  std::vector<nfs::CollisionPolygon>& out) {
    std::vector<Vec3> points;
    for (const Vec3& p : outline)
        if (points.empty() || !SamePlan(points.back(), p)) points.push_back(p);
    while (points.size() > 1 && SamePlan(points.front(), points.back())) points.pop_back();
    if (points.size() < 3 || std::fabs(PlanArea(points)) < 0.05) return false;

    if (points.size() == 3) {
        out.push_back(MakeGround(points.data(), 3, surface));
        return true;
    }
    if (points.size() == 4 && ConvexInPlan(points.data(), 4)) {
        out.push_back(MakeGround(points.data(), 4, surface));
        return true;
    }

    // Ear clipping, in plan, on a counter-clockwise copy.
    if (PlanArea(points) < 0.0) std::reverse(points.begin(), points.end());
    std::vector<size_t> left(points.size());
    for (size_t i = 0; i < left.size(); ++i) left[i] = i;
    size_t guard = 0;
    while (left.size() > 3 && guard++ < 10000) {
        bool clipped = false;
        for (size_t i = 0; i < left.size(); ++i) {
            const size_t ia = left[(i + left.size() - 1) % left.size()];
            const size_t ib = left[i];
            const size_t ic = left[(i + 1) % left.size()];
            const Vec3 &a = points[ia], &b = points[ib], &c = points[ic];
            if (Cross2(a, b, c) <= 1e-6) continue;   // reflex or flat
            bool inside = false;
            for (size_t j : left) {
                if (j == ia || j == ib || j == ic) continue;
                if (InTriangle(points[j].x, points[j].y, a, b, c)) { inside = true; break; }
            }
            if (inside) continue;
            const Vec3 tri[3] = { a, b, c };
            out.push_back(MakeGround(tri, 3, surface));
            left.erase(left.begin() + (ptrdiff_t)i);
            clipped = true;
            break;
        }
        if (!clipped) break;   // not a simple outline: fan what is left
    }
    for (size_t i = 1; i + 1 < left.size(); ++i) {
        const Vec3 tri[3] = { points[left[0]], points[left[i]], points[left[i + 1]] };
        if (std::fabs(Cross2(tri[0], tri[1], tri[2])) > 1e-6) out.push_back(MakeGround(tri, 3, surface));
    }
    return true;
}

void AppendStrip(const std::vector<Vec3>& left, const std::vector<Vec3>& right, u8 surface,
                 std::vector<nfs::CollisionPolygon>& out) {
    const size_t n = std::min(left.size(), right.size());
    for (size_t i = 0; i + 1 < n; ++i) {
        const Vec3 quad[4] = { left[i], left[i + 1], right[i + 1], right[i] };
        if (ConvexInPlan(quad, 4)) {
            out.push_back(MakeGround(quad, 4, surface));
        } else {
            const Vec3 a[3] = { quad[0], quad[1], quad[2] };
            const Vec3 b[3] = { quad[0], quad[2], quad[3] };
            if (std::fabs(Cross2(a[0], a[1], a[2])) > 1e-6) out.push_back(MakeGround(a, 3, surface));
            if (std::fabs(Cross2(b[0], b[1], b[2])) > 1e-6) out.push_back(MakeGround(b, 3, surface));
        }
    }
}

}
