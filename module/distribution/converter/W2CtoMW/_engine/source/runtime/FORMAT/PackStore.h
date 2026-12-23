#pragma once
#include "BoundedDisk.h"
namespace w2v2 {
namespace d=w2v2disk;
struct Entry {unsigned pack=0,kind=0,count=0,stride=0;std::uint64_t offset=0,bytes=0;unsigned crc=0;std::string id,key,sha;d::J meta;std::vector<d::Dep> deps;};
class PackStore {
 std::filesystem::path root_;std::map<std::string,Entry> entries_;std::map<unsigned,std::string> pages_,textures_;std::map<unsigned,std::string> names_;
public:
 std::string buildId;std::uint64_t indexBytes=0;
 void open(const std::filesystem::path& root,const std::string& manifestSha){
  root_=root;d::File mf(root/L"generation.json");d::need(mf.fullHash()==manifestSha,"generation not approved by exact lab launch check");auto m=d::parse(mf.read(0,mf.size,16*d::MiB),16*d::MiB);
  auto rb=d::unhex(d::str(m["buildRecipeHex"],32*d::MiB),16*d::MiB);auto recipe=d::parse(rb,16*d::MiB);buildId=d::sha(rb,"W2CMWv2.Build");d::need(buildId==d::str(m["buildId"],64),"build digest");std::map<std::string,d::J> expected;for(auto& a:recipe["assets"])d::need(expected.emplace(d::str(a["id"],64),a).second,"duplicate recipe id");
  auto origin=d::unhex(d::str(m["sourceManifestHex"],2*d::MaxMeta),d::MaxMeta),semantic=d::unhex(d::str(m["semanticDocumentHex"],2*d::MaxMeta),d::MaxMeta);auto sourceId=d::sha(origin,"W2CMWv2.Source"),semanticId=d::sha(semantic,"W2CMWv2.Semantic");d::need(sourceId==d::str(m["sourceWorldId"],64)&&semanticId==d::str(m["semanticWorldId"],64),"world identity");
  d::need(m["files"].size()==6,"six packs required");unsigned worlds=0;
  for(auto& f:m["files"]){unsigned kind=unsigned(d::uintv(f["kind"],6));auto name=d::str(f["name"]);static const char* allow[]={"","world.w2i","world.w2g","world-full.w2t","props.w2p","environment.w2e","collision.wmc"};d::need(kind&&name==allow[kind]&&names_.emplace(kind,name).second,"fixed full-quality file mapping");d::File file(root/std::filesystem::path(name));auto h=file.read(0,256,256);auto hc=d::r32(h,192);std::fill(h.begin()+192,h.begin()+196,0);
   d::need(!memcmp(h.data(),"W2MWPK2\0",8)&&d::r16(h,8)==2&&d::r16(h,10)==1&&d::r32(h,12)==256&&d::r32(h,16)==kind&&d::r32(h,20)==2&&d::r64(h,24)==3&&d::r32(h,184)==2&&d::r32(h,188)==1&&d::zeros(h,200,56)&&d::crc(h)==hc,"runtime header identity/CRC/features");
   d::need(d::r64(h,32)==file.size&&file.size==d::uintv(f["bytes"],UINT64_MAX)&&d::hex(h.data()+56,32)==sourceId&&d::hex(h.data()+88,32)==semanticId&&d::hex(h.data()+120,32)==buildId&&d::hex(h.data()+152,32)==d::sha(origin),"mixed generation");
   unsigned count=d::r32(h,48);auto at=d::r64(h,40);d::need(count<=65536&&d::r32(h,52)==128&&at>=256&&at%8==0,"bounded index table");indexBytes=d::add(indexBytes,d::mul(count,128));d::need(indexBytes<=d::MaxIndex,"runtime index budget");auto table=file.read(at,d::mul(count,128),d::MaxIndex);d::need(d::crc(table)==d::r32(h,196),"runtime table CRC");std::vector<std::pair<std::uint64_t,std::uint64_t>> ranges{{0,256}};if(count)ranges.emplace_back(at,at+table.size());
   auto region=[&](std::uint64_t off,std::uint64_t n,std::uint64_t budget,unsigned alignment,bool read){if(!n){d::need(!off,"empty range offset");return d::B{};}d::need(n<=budget&&off>=256&&off%alignment==0&&off<=file.size&&n<=file.size-off,"bounded indexed range");ranges.emplace_back(off,off+n);return read?file.read(off,n,budget):d::B{};};
   std::string prior;
   for(unsigned i=0;i<count;++i){std::size_t p=std::size_t(i)*128;Entry e;e.pack=kind;e.kind=d::r32(table,p+32);e.id=d::hex(table.data()+p,32);d::need(d::packFor(e.kind)==kind&&d::r32(table,p+36)==0&&d::zeros(table,p+112,16)&&(prior.empty()||prior<e.id),"record kind/order");prior=e.id;d::need(expected.count(e.id),"record absent from exact recipe");auto& a=expected.at(e.id);
    e.offset=d::r64(table,p+40);e.bytes=d::r64(table,p+48);e.count=d::r32(table,p+88);e.stride=d::r32(table,p+92);e.crc=d::r32(table,p+100);d::need(e.bytes==d::r64(table,p+56)&&d::r32(table,p+96)==0,"outer codec");auto mb=d::r32(table,p+72),dc=d::r32(table,p+76);d::need(mb&&mb<=d::MaxMeta&&dc<=1024,"record metadata dimensions");indexBytes=d::add(indexBytes,d::add(mb,d::mul(dc,40)));d::need(indexBytes<=d::MaxIndex,"aggregate index cap");
    auto meta=region(d::r64(table,p+64),mb,d::MaxMeta,8,true);auto deps=region(d::r64(table,p+80),d::mul(dc,40),40960,8,true);region(e.offset,e.bytes,d::MaxBlock,64,false);
    d::need(d::crc(meta)==d::r32(table,p+104)&&d::crc(deps)==d::r32(table,p+108)&&d::sha(meta)==d::str(a["metadataSha256"],64)&&d::sha(deps)==d::str(a["dependenciesSha256"],64)&&e.kind==d::uintv(a["kind"]),"index SHA/CRC against exact recipe");e.sha=d::str(a["payloadSha256"],64);e.meta=d::parse(meta,d::MaxMeta);e.key=d::str(e.meta["sourceKey"]);d::need(d::assetId(sourceId,e.kind,e.key)==e.id,"stable runtime asset id");
    for(unsigned j=0;j<dc;++j){auto q=std::size_t(j)*40;e.deps.push_back({d::r32(deps,q),d::r32(deps,q+4),d::hex(deps.data()+q+8,32)});}worlds+=e.kind==1;
    if(e.kind==21)d::need(pages_.emplace(unsigned(d::uintv(e.meta["sourceSection"])),e.id).second,"duplicate section");
    if(e.kind==32||e.kind==34)d::need(textures_.emplace(unsigned(std::stoul(d::str(e.meta["sourceTextureHash"]),nullptr,16)),e.id).second,"duplicate texture hash");
    d::need(entries_.emplace(e.id,std::move(e)).second,"duplicate asset");
   }
   std::sort(ranges.begin(),ranges.end());for(std::size_t i=1;i<ranges.size();++i)d::need(ranges[i-1].second<=ranges[i].first,"overlapping indexed range");d::need(ranges.back().second==file.size,"unowned file extent");
  }
  d::need(worlds==1&&entries_.size()==expected.size()&&pages_.size()==2169,"complete indexed world");
  std::map<std::string,unsigned> colors;
  for(auto& [id,e]:entries_){for(auto& dep:e.deps){auto it=entries_.find(dep.id);d::need(it!=entries_.end()&&dep.pack==it->second.pack&&d::targetKind(dep.role,it->second.kind),"missing typed dependency");}
   if(colors[id]==2)continue;std::vector<std::pair<std::string,std::size_t>> stack{{id,0}};colors[id]=1;while(!stack.empty()){d::need(stack.size()<=64,"dependency depth");auto& frame=stack.back();auto& current=entries_.at(frame.first);if(frame.second==current.deps.size()){colors[frame.first]=2;stack.pop_back();continue;}auto next=current.deps[frame.second++].id;d::need(colors[next]!=1,"dependency cycle");if(colors[next]!=2){colors[next]=1;stack.emplace_back(next,0);}}}
 }
 const auto& pages()const{return pages_;}const auto& entries()const{return entries_;}
 const Entry& page(unsigned id)const{return entries_.at(pages_.at(id));}
 const Entry* texture(unsigned hash)const{auto found=textures_.find(hash);if(found==textures_.end())return nullptr;auto e=&entries_.at(found->second);for(unsigned n=0;e->kind==34;++n){d::need(n<64&&e->deps.size()==1,"alias depth");auto next=&entries_.at(e->deps[0].id);d::need(next->meta["sourceSha256"]==e->meta["sourceSha256"],"alias payload digest");e=next;}return e;}
 const Entry& find(unsigned kind,const std::string& key)const{for(auto& [id,e]:entries_)if(e.kind==kind&&e.key==key)return e;throw std::runtime_error("required pack record absent");}
 d::B probe(const Entry& e,std::uint64_t relative,std::uint64_t n,std::uint64_t budget)const{d::need(relative<=e.bytes&&n<=e.bytes-relative,"bounded entry probe");d::File file(root_/std::filesystem::path(names_.at(e.pack)));return file.read(e.offset+relative,n,budget);}
 d::B read(const Entry& e)const{d::File file(root_/std::filesystem::path(names_.at(e.pack)));auto bytes=file.read(e.offset,e.bytes,d::MaxBlock);d::need(d::crc(bytes)==e.crc&&d::sha(bytes)==e.sha,"payload mismatch before use");return bytes;}
};
}
