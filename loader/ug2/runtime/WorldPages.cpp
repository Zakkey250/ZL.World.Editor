#include "WorldPages.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace zl::ug2 {
namespace {

static_assert(sizeof(Point) == 12 && sizeof(Contact) == 48 && sizeof(DrawPage) == 28);
constexpr size_t HeaderSize = 24;
constexpr size_t CellEntrySize = 12;

template <typename T>
bool Read(std::istream& input, T& value) {
    return static_cast<bool>(input.read(reinterpret_cast<char*>(&value), sizeof(T)));
}

bool Finite(Point p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

double Cross(double ax, double ay, double bx, double by) {
    return ax * by - ay * bx;
}

} // namespace

WorldPages::WorldPages(std::filesystem::path root) : root_(std::move(root)) {}

bool WorldPages::Open() {
    std::ifstream index(root_ / L"world.bin", std::ios::binary | std::ios::ate);
    const auto length = index.tellg();
    if (length < static_cast<std::streamoff>(HeaderSize)) return false;
    index.seekg(0);
    char magic[8];
    int32_t cellSize;
    uint32_t faces, cells, pages;
    if (!Read(index, magic) || std::string_view(magic, 8) != "ZLUG2W01" ||
        !Read(index, cellSize) || cellSize <= 0 || !Read(index, faces) || !faces ||
        !Read(index, cells) || !cells || !Read(index, pages) || !pages ||
        uint64_t(length) != HeaderSize + uint64_t(cells) * CellEntrySize + uint64_t(pages) * sizeof(DrawPage)) return false;

    std::map<Cell, uint32_t> loadedCells;
    for (uint32_t i = 0; i < cells; ++i) {
        int32_t x, y;
        uint32_t count;
        if (!Read(index, x) || !Read(index, y) || !Read(index, count) || !count || count > faces ||
            !loadedCells.emplace(Cell{x, y}, count).second) return false;
    }
    std::vector<DrawPage> loadedPages;
    for (uint32_t i = 0; i < pages; ++i) {
        DrawPage page;
        if (!Read(index, page) || !Finite(page.min) || !Finite(page.max) ||
            page.min.x > page.max.x || page.min.y > page.max.y || page.min.z > page.max.z ||
            (!loadedPages.empty() && loadedPages.back().id >= page.id)) return false;
        loadedPages.push_back(page);
    }
    cellSize_ = cellSize;
    faceCount_ = faces;
    cells_ = std::move(loadedCells);
    pages_ = std::move(loadedPages);
    activeCell_.reset();
    contacts_.clear();
    return true;
}

bool WorldPages::LoadContactCell(Point point) {
    if (cellSize_ == 0 || !Finite(point)) return false;
    const double x = std::floor(double(point.x) / cellSize_);
    const double y = std::floor(double(point.y) / cellSize_);
    if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) return false;
    const Cell cell{static_cast<int32_t>(x), static_cast<int32_t>(y)};
    if (activeCell_ == cell) return true;
    activeCell_.reset();
    contacts_.clear();
    const auto found = cells_.find(cell);
    if (found != cells_.end()) {
        const auto name = std::to_wstring(cell.first) + L"_" + std::to_wstring(cell.second) + L".bin";
        std::ifstream input(root_ / L"contact" / name, std::ios::binary | std::ios::ate);
        const auto length = input.tellg();
        if (length < 0 || uint64_t(length) != uint64_t(found->second) * sizeof(Contact)) return false;
        input.seekg(0);
        std::vector<Contact> loaded;
        if (found->second > loaded.max_size()) return false;
        loaded.resize(found->second);
        if (!input.read(reinterpret_cast<char*>(loaded.data()), length)) return false;
        for (const auto& face : loaded) {
            if (face.id >= faceCount_ || !Finite(face.a) || !Finite(face.b) || !Finite(face.c) || face.wall > 1)
                return false;
        }
        contacts_ = std::move(loaded);
    }
    activeCell_ = cell;
    return true;
}

std::optional<Ground> WorldPages::GroundBelow(Point point, float maxDrop) const {
    std::optional<Ground> ground;
    if (!Finite(point) || !std::isfinite(maxDrop) || maxDrop < 0) return ground;
    for (const auto& face : contacts_) {
        if (face.wall) continue;
        const auto& a = face.a;
        const auto& b = face.b;
        const auto& c = face.c;
        const double ux = double(b.x) - a.x, uy = double(b.y) - a.y;
        const double vx = double(c.x) - a.x, vy = double(c.y) - a.y;
        const double rx = double(point.x) - a.x, ry = double(point.y) - a.y;
        const double area = Cross(ux, uy, vx, vy);
        if (std::abs(area) < 1e-10) continue;
        const double u = Cross(rx, ry, vx, vy) / area;
        const double v = Cross(ux, uy, rx, ry) / area;
        if (u < -1e-6 || v < -1e-6 || u + v > 1.000001) continue;
        const auto height = static_cast<float>(a.z + u * (double(b.z) - a.z) + v * (double(c.z) - a.z));
        if (height <= point.z && height >= point.z - maxDrop && (!ground || height > ground->height))
            ground = Ground{height, face.surface};
    }
    return ground;
}

const DrawPage* WorldPages::NearestDrawPage(Point point, float radius) const {
    const DrawPage* nearest = nullptr;
    float best = radius * radius;
    for (const auto& page : pages_) {
        const float dx = point.x - std::clamp(point.x, page.min.x, page.max.x);
        const float dy = point.y - std::clamp(point.y, page.min.y, page.max.y);
        const float dz = point.z - std::clamp(point.z, page.min.z, page.max.z);
        const float distance = dx * dx + dy * dy + dz * dz;
        if (distance >= best) continue;
        best = distance;
        nearest = &page;
    }
    return nearest;
}

std::vector<char> WorldPages::ReadDrawPage(const DrawPage& page, size_t budget) const {
    std::ifstream input(root_ / L"draw" / (std::to_wstring(page.id) + L".bin"), std::ios::binary | std::ios::ate);
    const auto length = input.tellg();
    if (length < 4 || uint64_t(length) > budget) return {};
    input.seekg(0);
    std::vector<char> bytes(static_cast<size_t>(length));
    if (!input.read(bytes.data(), length)) return {};
    return bytes;
}

} // namespace zl::ug2
