#pragma once
// Relocatable, explicitly independent installations replace the development
// machine's absolute path gate. Saves and controls are never opened here.
static bool SourceDeploymentAllowed(){try{
 using namespace w2v2disk;
 auto directory=std::filesystem::weakly_canonical(std::filesystem::path(root).lexically_normal().parent_path());
 File file(directory/"W2CMWv2"/"installation.json");
 auto manifest=parse(file.read(0,file.size,8192),8192);
 need(uintv(manifest.at("schema"))==1&&str(manifest.at("packageId"))=="W2CMWv2"&&manifest.at("independentInstallation")==true,"independent V2 installation manifest required");
 need(str(manifest.at("quality"))=="X360"&&str(manifest.at("approvedIndexSha256"))==SourcePinnedIndexSha256,"V2 installation generation/quality mismatch");
 File configFile(directory/"Launch-SV-Safe.json");auto config=parse(configFile.read(0,configFile.size,65536),65536);
 auto below=[&](const std::filesystem::path& path){auto relative=std::filesystem::weakly_canonical(path).lexically_relative(directory);return path.is_absolute()&&!relative.empty()&&*relative.begin()!=L".."&&!relative.is_absolute();};
 auto statePath=std::filesystem::u8path(str(config.at("StatePath"))),data=std::filesystem::u8path(str(config.at("DataRoot")));
 need(below(statePath)&&below(data),"V2 Save Virtualizer state must remain inside this independent installation");
 File stateFile(statePath);auto state=parse(stateFile.read(0,stateFile.size,65536),65536);
 need(_wcsicmp(std::filesystem::u8path(str(state.at("GameDirectory"))).lexically_normal().c_str(),directory.c_str())==0,"V2 Save Virtualizer installation directory mismatch");
 need(str(state.at("InstallationId"))==str(manifest.at("saveVirtualizerInstallationId")),"V2 independent Save Virtualizer identity mismatch");
 for(auto key:{"ShadowProfileDirectory","VaultProfileDirectory"})need(below(std::filesystem::u8path(str(state.at(key)))),"V2 mutable profile path escapes the independent installation");
 return true;
 }catch(const std::exception&){++v2Failures;W2V2Status.error=10;return false;}}
