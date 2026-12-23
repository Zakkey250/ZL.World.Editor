#pragma once
// Stable per vehicle and CP leg: no frame-by-frame changes at a junction.
static unsigned YellowBranchChoice(unsigned key,unsigned hash,unsigned leg,unsigned count,unsigned raceSeed=0,unsigned lap=0){
 if(!count)return 0;unsigned x=key^(hash*0x9E3779B9u)^(leg*0x85EBCA6Bu)^(raceSeed*0xC2B2AE35u)^(lap*0x27D4EB2Fu);
 x^=x>>16;x*=0x7FEB352Du;x^=x>>15;x*=0x846CA68Bu;x^=x>>16;return x%(count+1);
}
