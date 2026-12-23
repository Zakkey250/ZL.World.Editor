#pragma once

#ifndef W2C_PUBLIC_BUILD
// This optional private compatibility bank is the existing Main blue-wall
// pack. Accept only that exact bank; a fresh install keeps its own stock look.
namespace previous_barrier_appearance {
constexpr char relative[]="W2CMWv2\\Native\\barrier-appearance.bin";
constexpr unsigned hashes[]={0x4245FE23u,0xC9046F25u};
constexpr int scrollS[]={-342,-1024};
constexpr size_t pixels[]={896,1399040}, imageBytes=1398128, bankBytes=2797184;
static std::array<w2v2disk::B,2> dds;

static bool Load(){
 using namespace w2v2disk;
 std::error_code ec;
 auto path=std::filesystem::path(root)/relative;
 if(!std::filesystem::exists(path,ec))return false;
 try{
  File f(path);auto bank=f.read(0,f.size,bankBytes);
  need(bank.size()==bankBytes&&sha(bank)=="ab965db48b31a72d9ea9cde18652d421dbbade54b47b842f6af38896e5e3c83c","legacy barrier bank identity");
  // Wrap the exact previous DXT5 mip chain for the V2 texture streamer.
  constexpr unsigned header[32]={0x20534444,124,659463,1024,1024,1048576,1,11,
   0,0,0,0,0,0,0,0,0,0,0,32,4,0x35545844,0,0,0,0,0,4198408,0,0,0,0};
  std::array<B,2> staged;
  for(unsigned i=0;i<2;++i){
   auto& image=staged[i];image.resize(sizeof(header)+imageBytes);
   memcpy(image.data(),header,sizeof(header));
   memcpy(image.data()+sizeof(header),bank.data()+pixels[i],imageBytes);
  }
  dds=std::move(staged);
  Log("PREVIOUS_BARRIER_APPEARANCE_READY textures=2 width=1024 height=1024 mips=11");
  return true;
 }catch(const std::exception& error){Log("PREVIOUS_BARRIER_APPEARANCE_SKIPPED reason=%s",error.what());return false;}
}

static const w2v2disk::B* Find(unsigned hash){
 if(!dds[0].empty())for(unsigned i=0;i<2;++i)if(hash==hashes[i])return &dds[i];
 return nullptr;
}
}
#endif
