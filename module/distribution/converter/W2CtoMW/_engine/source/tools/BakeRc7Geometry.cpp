#include "io/W2cMeshPack.h"
#include "io/W2cEditorModel.h"
#include "nfs/W2cWorld.h"
#include "source-format/Bundle.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;
namespace disk = w2v2disk;

static fs::path Path(const disk::J& value) {
    const auto text = value.get<std::string>();
    return fs::u8path(text);
}

static disk::B Read(const fs::path& path, disk::U maximum) {
    disk::File file(path);
    return file.read(0, file.size, maximum);
}

static void Write(const fs::path& path, const disk::B& data) {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    output.close();
    disk::need(bool(output), "Geometry write failed");
}

struct Source {
    w2source::Bundle bundle;
    disk::B materials;
};

static std::map<unsigned,std::vector<nfs::W2cPlacedModel>> ResolvePlacements(
        const disk::J& settings, const std::string& identity, const Source& base,
        std::map<unsigned,nfs::SolidObject>& models) {
    nfs::W2cWorld world;
    world.Open(Path(settings.at("game")), {}, false);
    disk::need(world.Generation()==base.bundle.buildId, "Placement model source differs from the authored base");
    const auto placements = Read(Path(settings.at("path")), disk::MiB);
    disk::need(disk::sha(placements)==settings.at("sha256").get<std::string>(), "Saved placement bytes changed");
    std::istringstream records(std::string(placements.begin(),placements.end()));
    std::string version, owner;
    records >> version >> owner;
    disk::need(version=="W2C-placements-1"&&owner==identity, "Saved placement world differs");
    std::vector<std::pair<unsigned,Aabb>> pages;
    for(const auto& [key,asset]:base.bundle.assets()){
        if(asset.kind!=21)continue;
        const auto metadata=base.bundle.metadata(asset);
        const unsigned section=unsigned(disk::uintv(metadata.at("sourceSection")));
        if(section==26000)continue;
        const auto& bounds=metadata.at("bounds");
        disk::bounds(bounds);
        pages.emplace_back(section,Aabb{{bounds[0],bounds[1],bounds[2]},{bounds[3],bounds[4],bounds[5]}});
    }
    std::map<unsigned,std::vector<nfs::W2cPlacedModel>> result;
    unsigned hash, count=0;
    while(records>>hash){
        Mat4 transform{};
        for(auto& row:transform.m)
            for(float& value:row)
                disk::need(bool(records>>value)&&std::isfinite(value)&&std::abs(value)<100000.f,
                           "Invalid saved model transform");
        disk::need(++count<=2048,"Saved model placement count");
        auto [model,inserted]=models.try_emplace(hash);
        if(inserted){
            char key[9];sprintf_s(key,"%08X",hash);
            if(settings.at("duplicateModels").contains(key)){
                const auto path=Path(settings.at("duplicates"))/(std::string(key)+".mesh");
                disk::need(disk::sha(Read(path,16*disk::MiB))==settings.at("duplicateModels").at(key).get<std::string>()
                           &&io::LoadW2cEditorModel(path,hash,model->second),"Saved duplicate model differs");
            } else {
                disk::need(world.ReadModel(hash,model->second),"Original source of a placed model is missing");
            }
        }
        const auto centre=transform.TransformPoint(model->second.bounds.Center());
        std::pair<float,float> best{FLT_MAX,FLT_MAX};
        unsigned selected=26000;
        for(const auto& [section,box]:pages){
            const Vec3 distance{std::max({box.min.x-centre.x,centre.x-box.max.x,0.f}),
                                std::max({box.min.y-centre.y,centre.y-box.max.y,0.f}),
                                std::max({box.min.z-centre.z,centre.z-box.max.z,0.f})};
            const std::pair<float,float> score{Length(distance),Length(box.Center()-centre)};
            if(score<best){best=score;selected=section;}
        }
        disk::need(selected!=26000,"Saved placement has no streaming page");
        result[selected].push_back({&model->second,transform});
    }
    disk::need(records.eof()&&count==settings.at("count").get<unsigned>(),"Saved placement inventory differs");
    return result;
}

int wmain(int argc, wchar_t** argv) {
    try {
        disk::need(argc == 3, "BakeRc7Geometry <plan.json> <new output directory>");
        const auto plan = disk::parse(Read(argv[1], disk::MiB), disk::MiB);
        const auto output = fs::absolute(argv[2]);
        disk::need(!fs::exists(output), "Choose a new geometry output directory");
        const auto editsPath = Path(plan.at("edits"));
        const auto editBytes = Read(editsPath, 256 * disk::MiB);
        disk::need(disk::sha(editBytes) == plan.at("editSha").get<std::string>(), "Editor layer fingerprint changed");
        nfs::W2cMeshEdits edits;
        edits.Load(editsPath, plan.at("world").get<std::string>());
        std::map<std::string,Source> sources;
        for (const auto& row : plan.at("sources")) {
            auto& source = sources[row.at("name").get<std::string>()];
            source.bundle.open(Path(row.at("path")), row.at("index").get<std::string>());
            source.materials = source.bundle.read(11, "effective-materials");
        }
        disk::need(fs::create_directory(output), "Could not create geometry output directory");
        auto planned = plan.at("sections");
        std::map<unsigned,nfs::SolidObject> authoredModels;
        std::map<unsigned,std::vector<nfs::W2cPlacedModel>> authored;
        if(plan.contains("modelPlacements")){
            const auto& base=sources.at("W2C");
            authored=ResolvePlacements(plan.at("modelPlacements"),plan.at("world").get<std::string>(),base,authoredModels);
            for(const auto& [section,placements]:authored){
                if(std::any_of(planned.begin(),planned.end(),[&](const disk::J& row){
                    return row.at("section").get<unsigned>()==section;
                }))
                    continue;
                const auto* original=base.bundle.find(21,"section/"+std::to_string(section));
                disk::need(original,"Saved placement page is missing");
                planned.push_back({{"section",section},{"source","W2C"},{"original",original->sha},
                                   {"input",original->sha},{"hidden",disk::J::array()},{"rewrite",false}});
            }
        }
        auto receipt = disk::J::array();
        std::set<unsigned> sections;
        for (const auto& row : planned) {
            const auto id = row.at("section").get<unsigned>();
            disk::need(sections.insert(id).second, "Repeated edited section");
            const auto& name = row.at("source").get<std::string>();
            auto& source = sources.at(name);
            const auto* asset = source.bundle.find(21, "section/" + std::to_string(id));
            disk::need(asset && asset->sha == row.at("original").get<std::string>(),
                       "Original world page differs from the saved project");
            const auto page = row.contains("replacement") ? Read(Path(row.at("replacement")), 16 * disk::MiB)
                                                         : source.bundle.read(*asset);
            disk::need(disk::sha(page) == row.at("input").get<std::string>(),
                       "Edits were authored against a different packed page");
            const auto hidden = row.at("hidden").get<std::set<unsigned>>();
            const auto summary = disk::validateGeometryPage(page);
            disk::need(summary.section == id, "Wrong edited section identity");
            for (unsigned draw : hidden) disk::need(draw < summary.draws, "Hidden draw exceeds its page");
            const auto out = output / ("section-" + std::to_string(id) + ".w2p");
            if (row.at("rewrite").get<bool>()||authored.count(id)) {
                const auto oraclePath = output / "geometry.tmp";
                const auto bankPath = output / "materials.tmp";
                const auto oracle = io::BuildW2cMeshOracle(page, source.materials, edits, hidden, authored[id],
                                                           nullptr, {}, edits.removedSections.count(id) != 0);
                Write(oraclePath, oracle);
                Write(bankPath, source.materials);
                io::RunW2cMeshRepacker(Path(plan.at("repacker")), oraclePath, bankPath, out);
                disk::need(disk::equivalence(oraclePath, out, bankPath).at("passed") == true,
                           "Edited geometry failed round-trip validation");
                fs::remove(oraclePath);
                fs::remove(bankPath);
            } else {
                Write(out, page);
            }
            const auto result = Read(out, 16 * disk::MiB);
            const auto packed = disk::validateGeometryPage(result);
            disk::need(packed.section == id, "Packed edited page has the wrong identity");
            receipt.push_back({{"section",id},{"source",name},{"original",asset->sha},
                               {"sha256",disk::sha(result)},{"draws",packed.draws},
                               {"triangles",packed.indices / 3},{"beforeTriangles",summary.indices / 3},
                               {"authoredPlacements",authored[id].size()}});
            std::cout << name << ' ' << id << ' ' << summary.indices / 3 << " -> "
                      << packed.indices / 3 << std::endl;
        }
        for (unsigned id : edits.Sections(true)) disk::need(sections.count(id), "Edited section missing from output");
        const auto text = receipt.dump(2);
        Write(output / "geometry.json", disk::B(text.begin(), text.end()));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
