#include "Loader.h"
#include "WorldPages.h"

#include <cmath>
#include <memory>

namespace frs {
namespace {

std::unique_ptr<zl::ug2::WorldPages> world;
bool triedMount = false;
bool reportedError = false;
DWORD lastSample = 0;
std::optional<int32_t> lastDraw;
std::optional<zl::ug2::Point> lastGroundSample;

} // namespace

void InstallExtensions() {}

void ExtensionsFrame() {
    if (!InGameplay()) return;
    const Inside inside;
    try {
        if (!triedMount) {
            triedMount = true;
            const auto root = std::filesystem::path(GameFolder()) / L"models" / L"zl-ug2";
            if (std::filesystem::exists(root / L"world.bin")) {
                auto pages = std::make_unique<zl::ug2::WorldPages>(root);
                if (pages->Open()) {
                    Log("ZL UG2 world mounted: draw=%zu cells=%zu faces=%zu", pages->DrawPages(), pages->Cells(), pages->Faces());
                    world = std::move(pages);
                } else {
                    Log("ZL UG2 world index invalid");
                }
            }
        }
        if (!world) return;
        const DWORD now = ::GetTickCount();
        if (now - lastSample < 500) return;
        lastSample = now;
        Pose pose;
        if (!PlayerPose(pose)) return;
        const zl::ug2::Point point{pose.position[0], pose.position[1], pose.position[2]};
        if (!world->LoadContactCell(point)) {
            if (!reportedError) Log("ZL UG2 contact cell could not be read");
            reportedError = true;
            return;
        }
        reportedError = false;
        if (const auto* page = world->NearestDrawPage(point, 256)) {
            if (lastDraw != page->id) {
                const auto data = world->ReadDrawPage(*page, 64 * 1024 * 1024);
                Log("ZL UG2 draw probe: section=%d bytes=%zu", page->id, data.size());
                lastDraw = page->id;
            }
        } else {
            lastDraw.reset();
        }
        if (!world->ActiveFaces()) {
            lastGroundSample.reset();
            return;
        }
        if (lastGroundSample && std::abs(lastGroundSample->x - point.x) < 1 &&
            std::abs(lastGroundSample->y - point.y) < 1 && std::abs(lastGroundSample->z - point.z) < .1f) return;
        lastGroundSample = point;
        const auto ground = world->GroundBelow({point.x, point.y, point.z + 3}, 20);
        if (ground) {
            Log("ZL UG2 ground probe: pose=(%.3f,%.3f,%.3f) height=%.3f surface=%08x faces=%zu outsideStock=%d",
                point.x, point.y, point.z, ground->height, ground->surface, world->ActiveFaces(),
                std::abs(point.x) >= 4096 || std::abs(point.y) >= 4096);
        }
    } catch (const std::exception& error) {
        Log("ZL UG2 page probe stopped: %s", error.what());
        world.reset();
    }
}

} // namespace frs
