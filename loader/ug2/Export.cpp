#include "io/SelectionImport.h"
#include "io/CollisionEdit.h"
#include "io/PlacementWrite.h"
#include "nfs/Collision.h"
#include "nfs/World.h"

#include <objbase.h>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

static size_t WriteContacts(const fs::path& contacts, const fs::path& source, const fs::path& stage) {
    std::ifstream input(contacts, std::ios::binary);
    std::vector<nfs::CollisionPolygon> polygons;
    Vec3 corners[3];
    unsigned char flags[2];
    while (input.read(reinterpret_cast<char*>(corners), sizeof(corners))) {
        if (!input.read(reinterpret_cast<char*>(flags), sizeof(flags))) return 0;
        auto face = collision::MakeGround(corners, 3, flags[0] ? nfs::kSurfaceSolidWall :
            flags[1] ? nfs::kSurfaceRoad : nfs::kSurfaceSidewalk);
        if (flags[0]) {
            face.attributes[3] |= 2;
            face.SyncFromAttributes();
        }
        polygons.push_back(face);
    }
    if (polygons.empty()) return 0;
    fs::path tracks = stage / L"TRACKS";
    fs::create_directories(tracks);
    for (const auto* name : {L"L4RA.BUN", L"STREAML4RA.BUN"}) {
        std::error_code error;
        fs::create_hard_link(source / name, tracks / name, error);
        if (error) fs::copy_file(source / name, tracks / name);
    }
    nfs::World staged;
    if (!staged.Open(tracks.wstring(), L"L4RA")) return 0;
    const auto models = (stage / L"models").wstring();
    staged.LoadAllSections();
    collision::Editor edit;
    edit.SetWorld(&staged);
    const auto added = edit.Add(polygons, L"ZL contacts");
    PlacementSavePlan save;
    if (added.empty() || !PlanPlacementSave(staged, models, save)) {
        std::fwprintf(stderr, L"%ls\n", save.report.c_str());
        return 0;
    }
    return WriteSectionSpans(save.spans, save.superseded, models, L"L4RA") == save.spans.size() ? added.size() : 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        std::fputs("Usage: ZlUg2Export <tracks directory> <scene.obj> <staging root>\n", stderr);
        return 2;
    }
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com)) return 2;
    const auto result = [&]() -> int {
        nfs::World world;
        if (!world.Open(argv[1], L"L4RA")) {
            std::fputs("Unable to open the UG2 Bayview world.\n", stderr);
            return 3;
        }
        world.LoadAllSections();
        const Vec3 origin{};
        ImportPlan plan;
        ImportSummary summary;
        const bool planned = PlanImport(world, argv[2], plan, &origin);
        if (plan.objectsRead) {
            if (!planned || plan.Empty() || plan.created.size() != plan.objectsRead) {
                std::fwprintf(stderr, L"Unable to prepare all %zu UG2 objects.\n%ls\n", plan.objectsRead, plan.report.c_str());
                return 4;
            }
            if (!ApplyImport(plan, argv[3], L"L4RA", summary) || !summary.objectsCreated) {
                std::fputs("Unable to write the UG2 section overlays.\n", stderr);
                return 5;
            }
        }
        auto contacts = fs::path(argv[2]).replace_extension(L".contacts");
        size_t faces = 0;
        if (fs::is_regular_file(contacts) && fs::file_size(contacts)) {
            faces = WriteContacts(contacts, argv[1], argv[3]);
            if (!faces) { std::fputs("Unable to write the UG2 collision overlays.\n", stderr); return 6; }
        }
        if (!summary.objectsCreated && !faces) return 7;
        std::printf("{\"pages\":%zu,\"objects\":%zu,\"contactCopies\":%zu}\n",
            plan.sectionSpans.size(), summary.objectsCreated, faces);
        return 0;
    }();
    CoUninitialize();
    return result;
}
