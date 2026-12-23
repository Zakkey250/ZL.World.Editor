#pragma once
#include "TriCityPanorama.generated.h"

// Keep edits and other city generations on their ordinary path. The replacement
// indices refer to an authenticated, unchanged vertex table and one source span.
static void ReduceNativePanorama(PageCpu& page,const std::string& digest){
 const auto* match=std::lower_bound(std::begin(panoPages),std::end(panoPages),page.id,
  [](const PanoPage& p,unsigned id){return p.section<id;});
 if(match==std::end(panoPages)||match->section!=page.id||digest!=match->sha)return;
 auto* patch=panoSpans+match->first;
 const auto* end=patch+match->count;
 std::vector<unsigned> cursor(page.blocks.size(),0);
 for(unsigned i=0;i<page.spans.size();++i){
  auto& span=page.spans[i];
  auto& block=page.blocks.at(span.chunk);
  auto* base=block.bytes.data()+size_t(block.vertices)*40;
  unsigned& next=cursor[span.chunk];
  if(patch!=end&&patch->span==i){
   w2v2disk::need(patch->count<=span.count&&patch->count%3==0,"panorama span shape");
   span.count=patch->count;
   memcpy(base+next*2,panoIndices+patch->first,span.count*2);
   ++patch;
  }else if(next!=span.local)memmove(base+next*2,base+span.local*2,span.count*2);
  span.local=next;
  next+=span.count;
 }
 w2v2disk::need(patch==end,"panorama span coverage");
 for(size_t i=0;i<page.blocks.size();++i){
  auto& b=page.blocks[i];
  if(cursor[i]==b.indices)continue;
  const size_t vertexBytes=size_t(b.vertices)*40;
  auto* base=b.bytes.data()+vertexBytes;
  memmove(base+size_t(cursor[i])*2,base+size_t(b.indices)*2,size_t(b.shadows)*2);
  b.indices=cursor[i];
  b.bytes.resize(vertexBytes+(size_t(b.indices)+b.shadows)*2);
 }
}
