#pragma once
// Lab-only observer of the effect selected for the native model packet.
static void (__cdecl* mwPropQueueOriginal)(void*,unsigned,unsigned,void*,void*,D3DMATRIX*,void*,void*,void*);
static void* mwPropShadowOptionOriginal=nullptr;
static const D3DMATRIX* mwPropAuditMatrices[2]{};
static constexpr unsigned mwPropAuditIds[]={4370,2728};

static void ObserveMwPropMatrix(unsigned id,const D3DMATRIX* matrix){
 if(!mwPropQueueOriginal)return;
 for(unsigned i=0;i<_countof(mwPropAuditIds);++i){
  if(id==mwPropAuditIds[i])mwPropAuditMatrices[i]=matrix;
 }
}

static unsigned FindMwPropAuditId(const D3DMATRIX* matrix){
 if(matrix){
  for(unsigned i=0;i<_countof(mwPropAuditIds);++i){
   if(matrix==mwPropAuditMatrices[i])return mwPropAuditIds[i];
  }
 }
 return 0;
}

static void __cdecl TraceMwPropQueue(void* a,unsigned b,unsigned c,void* effect,void* e,D3DMATRIX* matrix,void* light,void* h,void* i){
 const auto id=FindMwPropAuditId(matrix);
 if(id&&effect){
  const auto target=*reinterpret_cast<const BYTE* const*>(0x982A20);
  const auto bytes=static_cast<const BYTE*>(effect);
  const unsigned effectId=*reinterpret_cast<const unsigned*>(bytes+4);
  const unsigned pass=target?*reinterpret_cast<const unsigned*>(target+4):~0u;
  static std::set<std::array<unsigned,3>> seen;
  if(seen.insert({id,pass,effectId}).second){
   Log("MW_PROP_EFFECT id=%u target=%u effect=%u fx=%p light_context=%p sunset=%u render_xyz=%.3f,%.3f,%.3f",
       id,pass,effectId,*reinterpret_cast<void* const*>(bytes+0x48),light,GetModuleHandleA("SunSet.asi")!=nullptr,
       matrix->_41,matrix->_42,matrix->_43);
  }
 }
 mwPropQueueOriginal(a,b,c,effect,e,matrix,light,h,i);
}

static void __declspec(naked) MwPropShadowOptionRead(){
 __asm{
  push eax
  mov eax,0901830h
  mov dword ptr [eax],1
  pop eax
  jmp [mwPropShadowOptionOriginal]
 }
}

static void InstallMwPropShaderAudit(){
 if(!worldLogEnabled)return;
 if(WorldDiagnosticFlag(Path("W2CMWPublic/runtime.ini").c_str(),"Debug","AuditShadowDetail")){
  const BYTE guard[]={0x8B,0x44,0x24,0x08,0x8D,0x4C,0x24,0x10};
  auto site=reinterpret_cast<void*>(0x6C1EA7);
  if(!memcmp(site,guard,sizeof(guard))&&
     MH_CreateHook(site,MwPropShadowOptionRead,&mwPropShadowOptionOriginal)==MH_OK){
   if(MH_EnableHook(site)==MH_OK){
    *reinterpret_cast<int*>(0x901830)=1;
    Log("MW_PROP_AUDIT_SHADOW_DETAIL value=1 process_only=1");
   }else{
    MH_RemoveHook(site);
   }
  }
 }
 const BYTE queueGuard[]={0x55,0x8B,0xEC,0x83,0xE4,0xF0};
 auto queue=reinterpret_cast<void*>(0x6E0AB0);
 if(memcmp(queue,queueGuard,sizeof(queueGuard))||
    MH_CreateHook(queue,TraceMwPropQueue,reinterpret_cast<void**>(&mwPropQueueOriginal))!=MH_OK)return;
 if(MH_EnableHook(queue)!=MH_OK){
  MH_RemoveHook(queue);
  mwPropQueueOriginal=nullptr;
  return;
 }
 Log("MW_PROP_EFFECT_AUDIT_ACTIVE native_queue=006E0AB0");
}
