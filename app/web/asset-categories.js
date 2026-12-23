const categories={
 buildings:[
  ['住宅',/住宅|アパート|house|home|apart|residen|condo|townhouse|bungalow|_apt|_res_/i],
  ['店舗・商業',/店舗|商業|station|shop|store|mall|market|cafe|hotel|casino|restau|retail|bank/i],
  ['業務・公共',/業務|公共|office|cityhall|hospital|school|civic|library|police|firesta/i],
  ['産業・倉庫',/産業|倉庫|warehouse|factory|industry|industrial|depot|garage|hangar|logistic/i],
  ['設備・インフラ',/設備|tower|substation|plant|terminal|airport|bridge|silo|water/i]
 ],
 props:[
  ['工事・安全',/工事|安全|cone|barrier|barricade|guardrail|fence|bollard|workzone/i],
  ['照明',/照明|lamp|light|lantern|luminaire/i],
  ['標識・広告',/標識|広告|^xs[uos]?_|sign|signal|billboard|banner|poster|chevron/i],
  ['貨物・設備',/貨物|設備|container|crate|pallet|cargo|skip|tank|bin|dumpster|utility/i],
  ['街路家具・装飾',/家具|装飾|bench|chair|table|kiosk|statue|sculpt|hydrant|planter|postbox/i],
  ['車両',/車両|truck|trailer|carpark|_car_|bus|van|vehicle|airplane|aircraft/i]
 ]
};

export function assetCategory(group,id,name,sub=''){
 const words=[id,name,sub].join(' ');
 return categories[group]?.find(([,pattern])=>pattern.test(words))?.[0]??'その他';
}

export function assetCategories(group,values){
 const present=new Set(values);
 return ['すべて',...(categories[group]??[]).map(([name])=>name).filter(name=>present.has(name)),
  ...['インポート','その他'].filter(name=>present.has(name))];
}
