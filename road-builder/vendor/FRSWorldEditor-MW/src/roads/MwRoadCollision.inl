// Collision geometry excerpt from FRS World Editor MW src/roads/MwRoadExport.cpp.
Json Position(const Vec3& v) {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
        throw std::runtime_error("Road has a non-finite coordinate");
    return Json::array({v.x, v.y, v.z});
}

const char* Surface(u8 surface) {
    switch (surface) {
        case kSurfaceRoad: return "asphalt";
        case kSurfaceSidewalk: case kSurfaceWall: return "concrete";
        case kSurfaceGrass: return "grass";
        case 8: return "dirt";
        case 9: return "gravel";
        default: throw std::runtime_error("Unknown MW surface mapping");
    }
}

void AddTriangle(Json& output, Vec3 a, Vec3 b, Vec3 c, u8 surface, bool wall) {
    Vec3 normal = Cross(b - a, c - a);
    if (Dot(normal, normal) < 1e-10f) return;
    if (!wall && normal.z < 0) std::swap(b, c);
    output.push_back({{"surface", Surface(surface)}, {"wall", wall},
        {"mwVertices", {Position(nfs::EditorToMw(a)), Position(nfs::EditorToMw(b)), Position(nfs::EditorToMw(c))}}});
}

void AddArea(Json& output, const CollisionArea& area) {
    // Bezier junction outlines can be concave. Ear clipping preserves the
    // footprint instead of creating a fan across empty space.
    std::vector<Vec3> corners;
    for (const auto& point : area.outline)
        if (corners.empty() || Length(point - corners.back()) > 1e-4f) corners.push_back(point);
    if (corners.size() > 2 && Length(corners.front() - corners.back()) < 1e-4f) corners.pop_back();
    if (corners.size() < 3) return;
    const auto cross = [](const Vec3& a, const Vec3& b, const Vec3& c) { return Cross(b - a, c - a).z; };
    double winding = 0;
    const Vec3 origin = corners.front();
    for (size_t i = 1; i + 1 < corners.size(); ++i) winding += cross(origin, corners[i], corners[i + 1]);
    if (winding < 0) std::reverse(corners.begin(), corners.end());
    while (corners.size() > 3) {
        bool clipped = false;
        for (size_t i = 0; i < corners.size(); ++i) {
            const size_t prev = (i + corners.size() - 1) % corners.size(), next = (i + 1) % corners.size();
            const auto& a = corners[prev];
            const auto& b = corners[i];
            const auto& c = corners[next];
            const float turn = cross(a, b, c);
            if (turn < -1e-5f) continue;
            if (turn > 1e-5f) {
                bool contains = false;
                for (size_t j = 0; j < corners.size(); ++j) {
                    if (j == prev || j == i || j == next) continue;
                    const auto& p = corners[j];
                    if (cross(a, b, p) >= 0 && cross(b, c, p) >= 0 && cross(c, a, p) >= 0) { contains = true; break; }
                }
                if (contains) continue;
                AddTriangle(output, a, b, c, area.surface, false);
            }
            corners.erase(corners.begin() + i);
            clipped = true;
            break;
        }
        if (!clipped) throw std::runtime_error("Road collision outline intersects itself");
    }
    AddTriangle(output, corners[0], corners[1], corners[2], area.surface, false);
}

void AddCollision(Json& output, const MeshPiece& piece, bool tagSidewalks=false) {
    for (const auto& strip : piece.strips) {
        if (strip.right.size() != strip.left.size()) throw std::runtime_error("Mismatched road collision strip");
        const size_t first=output.size();
        for (size_t i = 1; i < strip.left.size(); ++i) {
            AddTriangle(output, strip.left[i - 1], strip.right[i - 1], strip.left[i], strip.surface, false);
            AddTriangle(output, strip.right[i - 1], strip.right[i], strip.left[i], strip.surface, false);
        }
        if (tagSidewalks && strip.namedSurface) for (size_t i=first;i<output.size();++i) output[i]["sidewalkMaterial"]=true;
    }
    for (const auto& area : piece.areas) AddArea(output, area);
    for (const auto& face : piece.overhead)
        AddTriangle(output, face[0], face[1], face[2], kSurfaceWall, true);
    for (const auto& wall : piece.walls) {
        // WMC walls have finite geometry. Use the FRS collision viewer's
        // barrier span for the source tool's heightless wall.
        const float bottom = wall.barrier ? -0.5f : 0.0f;
        const float top = wall.barrier ? 3.0f : wall.height;
        for (size_t i = 1; i < wall.points.size(); ++i) {
            const auto a = wall.points[i - 1], b = wall.points[i];
            const Vec3 low{0, 0, bottom}, high{0, 0, top};
            AddTriangle(output, a + low, b + low, a + high, wall.surface, true);
            AddTriangle(output, b + low, b + high, a + high, wall.surface, true);
        }
    }
}

