#pragma once

// A file-overload provider also redirects the loader's own TRACKS reads.
// Verify the exact original component digest after reversing the CARP append.
static bool BayviewRoadMasterMatches(w2v2disk::File& master,const std::string& expected){
 using namespace w2v2disk;
 if(master.size>16*MiB)return false;
 const auto actual=master.fullHash();
 if(actual==expected)return true;
 const auto directory=std::filesystem::path(root)/"W2CMWPublic"/"AddOns"/"Bayview";
 if(!std::filesystem::exists(directory/"road-overlay.json"))return false;
 File proofFile(directory/"road-overlay.json"),mountFile(directory/"mount.json");
 auto proof=parse(proofFile.read(0,proofFile.size,128*1024),128*1024);
 auto mount=parse(mountFile.read(0,mountFile.size,1024*1024),1024*1024);
 keys(proof,{"schema","build","chunk","end","added","edits","result"});
 if(proof.at("schema")!=1||mount.at("baseBuildId")!=v2Store.buildId||
    proof.at("build")!=mount.at("buildId")||proof.at("result")!=actual)return false;
 auto original=master.read(0,master.size,16*MiB);
 size_t start=uintv(proof.at("chunk"),master.size),end=uintv(proof.at("end"),master.size);
 size_t added=uintv(proof.at("added"),master.size);
 if(start+8>end||added==0||end+added>original.size()||r32(original,start)!=0x3b800||
    r32(original,start+4)!=end+added-start-8)return false;
 original.erase(original.begin()+end,original.begin()+end+added);
 const auto& edits=proof.at("edits");
 if(!edits.is_array()||edits.empty()||edits.size()>4096)return false;
 size_t previous=start+3;
 for(const auto& edit:edits){
  if(!edit.is_array()||edit.size()!=2)return false;
  size_t pos=uintv(edit[0],end);
  if(pos<=previous||pos>=end)return false;
  original[pos]=static_cast<unsigned char>(uintv(edit[1],255));previous=pos;
 }
 if(r32(original,start+4)!=end-start-8||sha(original)!=expected)return false;
 Log("BAYVIEW_ROAD_OVERLAY_VERIFIED base=%s overlay=%s",expected.c_str(),actual.c_str());
 return true;
}
