#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace zl::ug2 {

struct Point {
    float x, y, z;
};

struct Contact {
    uint32_t id;
    Point a, b, c;
    uint32_t surface, wall;
};

struct DrawPage {
    int32_t id;
    Point min, max;
};

struct Ground {
    float height;
    uint32_t surface;
};

class WorldPages {
public:
    explicit WorldPages(std::filesystem::path root);
    bool Open();
    bool LoadContactCell(Point point);
    std::optional<Ground> GroundBelow(Point point, float maxDrop) const;
    const DrawPage* NearestDrawPage(Point point, float radius) const;
    std::vector<char> ReadDrawPage(const DrawPage& page, size_t budget) const;

    size_t Cells() const { return cells_.size(); }
    size_t Faces() const { return faceCount_; }
    size_t DrawPages() const { return pages_.size(); }
    size_t ActiveFaces() const { return contacts_.size(); }

private:
    using Cell = std::pair<int32_t, int32_t>;

    std::filesystem::path root_;
    int32_t cellSize_ = 0;
    uint32_t faceCount_ = 0;
    std::map<Cell, uint32_t> cells_;
    std::vector<DrawPage> pages_;
    std::optional<Cell> activeCell_;
    std::vector<Contact> contacts_;
};

} // namespace zl::ug2
