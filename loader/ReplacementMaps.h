#pragma once

// Use the same loader for native track map and 8x8 radar TPKs as W2C. Only
// full-world names are aliased. Race and Event Loader maps retain ownership.
static void RegisterReplacementMaps(){
 using namespace w2v2disk;
 const auto dir=std::filesystem::path(root)/"ZL.StockRockport";
 File receipt(dir/"map-coordinates.json"),pack(dir/"map-textures.bin");
 const auto map=parse(receipt.read(0,receipt.size,65536),65536);
 need(uintv(map.at("schema"))==1 && map.at("buildId")==v2Store.buildId,
      "replacement map assembly");
 need(uintv(map.at("size"))==2048 && uintv(map.at("radarTiles"))==64 &&
      pack.size==8399872 && pack.fullHash()==str(map.at("textureSha256"),64),
      "replacement map texture bank");
 const auto& calibration=map.at("calibration");
 const auto left=number(calibration.at("left")),bottom=number(calibration.at("bottom")),
            width=number(calibration.at("width"));
 need(std::abs(left)<100000 && std::abs(bottom)<100000 && width>=60 && width<100000,
      "replacement map calibration");
 world_radar::World={float(left),float(bottom),float(width),0};
 const auto hash=[](const std::string& name){
  unsigned value=0xffffffffu;
  for(unsigned char c:name)value=value*33u+c;
  return value;
 };
 for(const std::string prefix:{"","_"})for(const std::string suffix:{"","_UNLOCK_1","_UNLOCK_2"}){
  sourceMapAliases.emplace(hash(prefix+"TRACK_MAP"+suffix),hash("ZL_WORLD_MAP"));
  for(int i=0;i<64;++i){
   const auto n=std::to_string(i);
   sourceMapAliases.emplace(hash(prefix+"MINI_MAP"+suffix+"_CHOP"+n),hash("ZL_RADAR_"+n));
  }
 }
 need(sourceMapAliases.size()==390,"replacement map aliases");
 sourceNativeResourceNames.emplace_back("ZL.StockRockport\\map-textures.bin");
 Log("ZL_REPLACEMENT_MAP_REGISTERED tiles=64 left=%.3f bottom=%.3f width=%.3f",left,bottom,width);
}

static bool InstallReplacementMaps(){
 return InstallSourceNativeResources();
}
