#pragma once

struct KantoFixtureRange {unsigned page, draw, first, count, shadow;};
using KantoIndices=std::pair<unsigned,unsigned>;
struct KantoPageCuts {
 std::map<unsigned,std::vector<KantoIndices>> draws;
 std::vector<KantoIndices> shadow;
};
static unsigned kantoFixtureCount=0,kantoFixtureFirst=0;
static std::vector<unsigned> kantoFixtureOffsets;
static std::vector<KantoFixtureRange> kantoFixtureRanges;
static std::map<unsigned,KantoPageCuts> kantoFixtureCuts;

static void ReadKantoFixtureRanges(unsigned count){
 using namespace w2v2disk;
 w2source::Cursor rows(SourceBytes(61,"native/kanto-fixture-ranges"));
 need(rows.get<unsigned>()==1&&rows.get<unsigned>()==count,"KANTO fixture range header");
 const unsigned n=rows.get<unsigned>();
 need(n>=count&&n<=1200000&&rows.remaining()==U(count+1)*4+U(n)*20,"KANTO fixture range size");
 std::vector<unsigned> offsets(count+1);
 rows.read(offsets.data(),offsets.size()*4);
 need(offsets.front()==0&&offsets.back()==n,"KANTO fixture range offsets");
 for(unsigned i=0;i<count;++i)need(offsets[i]<offsets[i+1],"KANTO fixture has no baked faces");
 std::vector<KantoFixtureRange> ranges(n);
 for(auto& range:ranges){
  range=rows.get<KantoFixtureRange>();
  const auto page=sections.find(range.page);
  need(page!=sections.end()&&range.draw<page->second.header.meshes&&range.count&&range.count%3==0&&
       range.first%3==0&&U(range.first)+range.count<=page->second.header.indices&&
       (range.shadow==~0u||(range.shadow%3==0&&U(range.shadow)+range.count<=page->second.header.indices)),
       "KANTO fixture triangle range");
 }
 rows.end();
 kantoFixtureOffsets=std::move(offsets);
 kantoFixtureRanges=std::move(ranges);
 kantoFixtureCount=count;
}

static const KantoPageCuts* KantoCuts(unsigned section){
 if(kantoFixtureCuts.empty())return nullptr;
 const auto row=kantoFixtureCuts.find(section);
 return row==kantoFixtureCuts.end()?nullptr:&row->second;
}

static const std::vector<KantoIndices>* KantoDrawCuts(const KantoPageCuts* page,unsigned draw){
 if(!page)return nullptr;
 const auto row=page->draws.find(draw);
 return row==page->draws.end()?nullptr:&row->second;
}

static std::span<const PageSpan> KantoSpanFragments(std::span<const PageSpan> spans,
        const std::vector<KantoIndices>* cuts,std::vector<PageSpan>& fragments){
 if(!cuts||cuts->empty())return spans;
 fragments.clear();
 for(const auto& span:spans){
  const unsigned end=span.first+span.count;
  auto first=span.first;
  const auto emit=[&](unsigned stop){
   if(stop<=first)return;
   auto part=span;
   part.first=first;
   part.local+=first-span.first;
   part.count=stop-first;
   fragments.push_back(part);
  };
  for(const auto& [lo,hi]:*cuts){
   if(hi<=first)continue;
   if(lo>=end)break;
   emit(lo);
   first=hi;
   if(first>=end)break;
  }
  emit(end);
 }
 return fragments;
}
