#pragma once

// Keep W2C's selected Palmont exports and add only private smackable rows.
// The loader's normal Publish() verifies that MW resolves every new collection.
static void StageSourcePropVault(const w2v2disk::B& base){
 using namespace public_pursuit_overlay;
 if(!zlAssemblyStore)return;
 const auto& addon=zlAssemblyStore->bundle();
 const auto entry=addon.find(62,"native-vault/prop-attributes.bin");
 if(!entry)return;
 need(entry->bytes<=16*MiB,"source physics bank extent");
 auto bytes=addon.read(*entry);
 const auto next=Inspect(bytes);
 std::set<uint64_t> original,selected;
 for(const auto& row:Rows(base,Inspect(base)))original.insert(Key(row));
 if(!reuseExisting)for(const auto& row:additions)selected.insert(Key(row));
 std::vector<Row> publish;
 std::set<unsigned> physics;
 for(const auto& row:Rows(bytes,next)){
  if(!original.erase(Key(row))){
   need(row.cls==0xce70d7db&&physics.insert(row.key).second,"source physics collection type");
   publish.push_back(row);
  }else if(selected.erase(Key(row)))publish.push_back(row);
 }
 need(original.empty()&&selected.empty()&&!physics.empty(),"source physics parent closure");
 Stage(std::move(bytes),next,std::move(publish),false);
 sourcePropAttributes=std::move(physics);
 Log("SOURCE_PROP_ATTRIBUTES_STAGED profiles=%u",unsigned(sourcePropAttributes.size()));
}
