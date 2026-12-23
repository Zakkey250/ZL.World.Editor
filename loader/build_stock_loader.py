"""Add the native Rockport mode to the shared W2C runtime."""
from pathlib import Path
import os
import shutil
import subprocess
from replacement_maps import configure_replacement_maps
from build_kanto_surface import build_kanto_surface, configure_kanto_surface


def build_projection(native):
    source = Path(__file__).with_name("BayviewTerrainProjection.hlsl")
    compiler = shutil.which("fxc")
    if not compiler:
        kits = Path(os.environ["ProgramFiles(x86)"])/"Windows Kits/10/bin"
        versions = [p for p in kits.glob("*/x64/fxc.exe") if p.parents[1].name[:1].isdigit()]
        if not versions:
            raise FileNotFoundError("Windows SDK fxc.exe is required to build the Rockport shaders")
        compiler = max(versions,key=lambda p:tuple(map(int,p.parents[1].name.split("."))))
    for entry in ("BayviewColor","BayviewDepth"):
        subprocess.run([compiler,"/nologo","/T","vs_3_0","/E",entry,"/O3","/Gis","/I",native,
                        "/Fh",native/(entry+".generated.h"),"/Vn",entry+"Code",source],check=True)
    for entry, original in (("BayviewSurface","PS"),("BayviewSurfaceVisibility","PSVisibility")):
        subprocess.run([compiler,"/nologo","/T","ps_3_0","/E",entry,"/O3","/I",native,
                        "/Fh",native/("EnvironmentShader"+original+".generated.h"),
                        "/Vn","envShader"+original,source],check=True)
    build_kanto_surface(native, compiler)


def configure_facade(edit):
    native = "NativeLoader.cpp"
    edit(native, "constexpr unsigned ucSignLetteringFlag", "constexpr unsigned bayviewFacadeLayer=0x40000000u;\nconstexpr unsigned ucSignLetteringFlag")
    edit(native, "(!frontOnly&&(r.usage==1||r.blend||(r.flags&2)))",
         "(!frontOnly&&((r.flags&2)||(!(r.flags&bayviewFacadeLayer)&&(r.usage==1||r.blend))))")
    edit(native, "unsigned repeat=0,bool frontOnly=false){auto r=MaterialOf(hash);",
         "unsigned repeat=0,bool frontOnly=false,bool shadedFacade=false){auto r=MaterialOf(hash);")
    edit("PagedRender.h","ApplyTerrainMaterial(bindings,draw.texture,repeat,frontOnly);",
         "ApplyTerrainMaterial(bindings,draw.texture,repeat,frontOnly,environment&&!envDepthPass);")
    edit(native, "target.SetRenderState(D3DRS_SRCBLEND,src);",
         "if(shadedFacade&&(r.flags&bayviewFacadeLayer)&&r.blend==2){src=D3DBLEND_INVDESTCOLOR;dst=D3DBLEND_ONE;}\n target.SetRenderState(D3DRS_SRCBLEND,src);")
    edit("Environment.h", "material.blend==2?1.f:0.f",
         "material.blend==2?((material.flags&bayviewFacadeLayer)?2.f:1.f):0.f")


def configure(native):
    def edit(name, old, new):
        file=native/name
        source=file.read_text(encoding="utf-8")
        if source.count(old)!=1:
            raise ValueError(f"Unexpected stock adapter anchor in {name}: {old[:80]}")
        file.write_text(source.replace(old,new),encoding="utf-8")
    build_projection(native)
    configure_facade(edit)
    for name in ("StockCity.h","StockCityCollision.h","StockCityView.h","StockTeleport.h","StockSafehouses.h",
                 "KantoPropMotion.h","KantoPropVisuals.h","KantoFixtureRanges.h","KantoFixturePhysics.h",
                 "BayviewTerrainProjection.h","WorldMode.h"):
        shutil.copyfile(Path(__file__).with_name(name), native/name)
    n="NativeLoader.cpp"
    state="static FILE* logFile;static char root[MAX_PATH];static LARGE_INTEGER frequency;"
    edit(n,state,state+'''
static bool stockWorld=false;
static bool stockReplacement=false;
static bool stockKantoProps=false;
static bool stockKantoWorldFixtures=false;
static bool stockReplacementFastStart=false;
static bool stockReplacementBeforeSpawn=true;
static DWORD stockReplacementFirstDrive=0;
static bool HasWorldPath(const char* relative,bool directory=false){
 const auto attributes=GetFileAttributesA((std::string(root)+relative).c_str());
 return attributes!=INVALID_FILE_ATTRIBUTES && bool(attributes&FILE_ATTRIBUTE_DIRECTORY)==directory;
}''')
    edit(n, "#include <windows.h>", "#include <windows.h>\n#include <span>")
    edit(n, '#include "NativeProps.h"', '#include "KantoFixtureRanges.h"\n#include "NativeProps.h"')
    edit(n,'#include "SourcePublicPursuitVault.h"',
         '#include "SourcePublicPursuitVault.h"\n#include "StockCity.h"\n#include "StockSafehouses.h"')
    edit(n,'if(!editorStock){TickEventBridge();TraceEventBarrierCull(self,view);}',
         'if(stockReplacement)TickStockSafehouses();if(!editorStock){TickEventBridge();TraceEventBarrierCull(self,view);}')
    edit(n,'#include "BayviewPanorama.h"','#include "BayviewPanorama.h"\n#include "StockCityView.h"\n#include "BayviewTerrainProjection.h"')
    edit(n,' }renderStage=4;',' }renderStage=4;\n if(stockWorld&&mainView)UpdateStockCityView(passPosition);')
    edit(n,'if(atmosphereView&&(environment||(!envDepthPass&&environmentInstalled)))DrawBayviewPanorama',
         'if((!stockWorld||stockCameraInBayview)&&atmosphereView&&(environment||(!envDepthPass&&environmentInstalled)))DrawBayviewPanorama')
    # The stock game owns the sky and ocean. Its original scenery draw has
    # already run. Only the exported city's own authored skyline is additive.
    view=(native/n).read_text(encoding="utf-8")
    first=view.index(" if(AtmosphereSkyV2Present()){",view.index("const bool atmosphereView=mainView"))
    last=view.index(" if((!stockWorld||stockCameraInBayview)&&atmosphereView",first)
    stock_atmosphere="atmosphereMainSkyDrawn=atmosphereMirrorSkyDrawn=atmosphereOceanDrawn=false;"
    edit(n,view[first:last],f" if(stockWorld){{{stock_atmosphere}}}else{{\n"+view[first:last]+" }\n")
    edit(n,"const RenderFrustum frustum(clip);auto pageStats=DrawPagedTerrain",
         "const bool cityProjection=stockWorld&&environment&&BeginBayviewTerrainProjection(view,projection);\n const RenderFrustum frustum(clip);auto pageStats=DrawPagedTerrain")
    edit(n,"if(environment||(!envDepthPass&&environmentInstalled)){DrawEnvironmentMotions",
         "if(cityProjection)device->SetVertexShader(envDepthPass?envDepthVS:envVS);\n if(environment||(!envDepthPass&&environmentInstalled)){DrawEnvironmentMotions")
    for name in ("runtime.ini","runtime.log"):
        old=f'"W2CMWPublic\\\\{name}"'
        stock=f'"ZL.World.Loader\\\\{name}"'
        legacy=f'"ZL.StockRockport\\\\{name}"'
        edit(n,'tail='+old,'tail=stockWorld?(HasWorldPath("ZL.World.Loader\\\\runtime.ini")?'+stock+':'+legacy+'):'+old)
    edit("SourceProps.h",'len>5&&len<64&&!memcmp(text,"w2v2_",5)',
         'len>0&&len<64&&(stockWorld||(len>5&&!memcmp(text,"w2v2_",5)))')
    edit("SourceProps.h","staged.push_back(std::move(p));\n }input.end();",
         "// Stock rows supply the prototypes for addon placements.\n  if(!stockWorld)staged.push_back(std::move(p));\n }input.end();")
    edit("SourceProps.h","need(count<=50000&&rows.size()==8+U(count)*32&&bank.size()==8+U(templates)*64,\"UC prop pose dimensions\");",
         """need(count<=(stockKantoWorldFixtures?100000u:50000u)&&rows.size()==8+U(count)*32&&bank.size()==8+U(templates)*64,"UC prop pose dimensions");
   if(bayview&&stockKantoWorldFixtures){
    need(count==kantoFixtureCount&&!profileKeys.empty(),"KANTO fixture pose count");
    kantoFixtureFirst=nextId;
   }""")
    edit("NativeProps.h","static void PropObstacleOwnerGone(unsigned);",
         "static void PropObstacleOwnerGone(unsigned);\nstatic void RememberKantoFixture(NativeProp&,bool);")
    edit("NativeProps.h","activeProps.erase(owner);owner->spawner=nullptr;owner->sim=nullptr;",
         "if(stockKantoWorldFixtures)RememberKantoFixture(*owner,true);\n activeProps.erase(owner);owner->spawner=nullptr;owner->sim=nullptr;")
    edit("NativeProps.h","if(sourceRuntime){propCollisionReady=RegisterSourcePropConvex();return;}",
         "if(sourceRuntime){propCollisionReady=(stockWorld&&!stockKantoProps)||RegisterSourcePropConvex();return;}")
    edit("NativeProps.h","bool sourceSingle=!p.authored&&PursuitPayloadOwner(&p)",
         "bool sourceSingle=(!p.authored||(stockKantoProps&&ucPropVisuals.count(p.id)))&&PursuitPayloadOwner(&p)")
    edit("NativeProps.h","if(envMotionsReady&&!p->nativeFractured&&ucPropVisuals.count(p->id))return;",
         "if(ucPropVisuals.count(p->id)&&(stockKantoProps||(envMotionsReady&&!p->nativeFractured)))return;")
    edit("NativeProps.h","auto& p=**it;if(PropDistance(p)<230.f*230.f){",
         """auto& p=**it;
  const bool fixture=stockKantoProps&&ucPropVisuals.count(p.id);
  const float retirement=stockKantoWorldFixtures?145.f:(fixture?500.f:230.f);
  const float dx=p.last._43-cameraPosition.x,dy=-p.last._41-cameraPosition.y;
  if(PropDistance(p)<retirement*retirement||
     (fixture&&p.nativeTouched&&dx*dx+dy*dy<retirement*retirement)){""")
    edit("NativeProps.h","static void DrawUcPropVisuals(const D3DMATRIX& clip,bool shaded){",
         '#include "KantoPropVisuals.h"\nstatic void DrawUcPropVisuals(const D3DMATRIX& clip,bool shaded){')
    edit(n,"DrawUcPropVisuals(clip,environment);",
         "if(stockKantoProps)DrawKantoFixtureVisuals(clip,environment,mainView);else DrawUcPropVisuals(clip,environment);")
    edit("PagedRender.h","auto& page=*s.page;++stats.sections;",
         "auto& page=*s.page;++stats.sections;\n  const auto* fixtureCuts=KantoCuts(id);\n  std::vector<PageSpan> fixtureFragments;")
    edit("PagedRender.h","for(unsigned j=begin;j<begin+n;++j){auto& span=page.spans[j];",
         """const auto fixtureSpans=KantoSpanFragments(std::span<const PageSpan>(page.spans).subspan(begin,n),
       KantoDrawCuts(fixtureCuts,ordinal),fixtureFragments);
   for(const auto& span:fixtureSpans){""")
    edit("WorldShadowBridge.h","auto& page=*section.page;",
         "auto& page=*section.page;\n  const auto* fixtureCuts=KantoCuts(id);\n  std::vector<PageSpan> fixtureFragments;")
    edit("WorldShadowBridge.h","for(const auto& span:page.shadowSpans){",
         """for(const auto& span:KantoSpanFragments(page.shadowSpans,
        fixtureCuts?&fixtureCuts->shadow:nullptr,fixtureFragments)){""")
    edit("WorldShadowBridge.h","for(unsigned i=begin;i<begin+n;++i){\n    const auto& span=page.spans[i];",
         """for(const auto& span:KantoSpanFragments(std::span<const PageSpan>(page.spans).subspan(begin,n),
          KantoDrawCuts(fixtureCuts,ordinal),fixtureFragments)){""")
    edit("WorldShadowBridge.h","device->SetVertexDeclaration(envDepthPropDecl);",
         "count+=DrawKantoFixtureShadows(frustum);\n device->SetVertexDeclaration(envDepthPropDecl);")
    edit("NativeProps.h","static void TickNativeProps(){",
         '#include "KantoPropMotion.h"\n#include "KantoFixturePhysics.h"\nstatic void TickNativeProps(){')
    edit("NativeProps.h","lastScan=now;propSpawnQueue.clear();for(auto& p:nativeProps)",
         """lastScan=now;propSpawnQueue.clear();
 if(stockKantoWorldFixtures){
  const unsigned queued=QueueKantoWorldFixtures();
  static DWORD lastReport=0;
  if(worldLogEnabled&&now-lastReport>5000){
   lastReport=now;Log("KANTO_FIXTURE_STREAM active=%u queued=%u",unsigned(activeProps.size()),queued);
  }
 }else for(auto& p:nativeProps)""")
    edit("NativeProps.h","added<(initialWorldHold?16u:2u)",
         "added<(initialWorldHold?16u:(stockKantoWorldFixtures?6u:2u))")
    edit("NativeProps.h","PropDistance(p)>180.f*180.f)continue;",
         "PropDistance(p)>(stockKantoWorldFixtures?110.f*110.f:180.f*180.f))continue;")
    edit("NativeProps.h","if(worldLogEnabled&&p.sourceAttribute&&p.sim&&boardTick>=p.boardSample+250)",
         """if(stockKantoProps&&p.sourceAttribute&&p.sim&&boardDt>0){
   auto* body=static_cast<NFSPluginSDK::MW05::ISimable*>(p.sim)->GetRigidBody();
   if(body)DampKantoFixture(body,boardDt);
  }
  if(worldLogEnabled&&p.sourceAttribute&&p.sim&&boardTick>=p.boardSample+250)""")
    edit("NativeProps.h","p.boardSample=DWORD(boardTick);auto* body=",
         """p.boardSample=DWORD(boardTick);
   if(stockKantoProps&&SimMatrix(p.sim,p.last))Log("KANTO_PROP_POSE id=%u at=%.3f,%.3f,%.3f up=%.3f,%.3f,%.3f",
      p.id,p.last._41,p.last._42,p.last._43,p.last._21,p.last._22,p.last._23);
   auto* body=""")
    edit("NativeProps.h"," LoadCarbonBreakerPrototype();\n if(sourceRuntime&&!sourceSequencesReady)return;",
         " if(!stockWorld){LoadCarbonBreakerPrototype();if(sourceRuntime&&!sourceSequencesReady)return;}")
    edit("NativeProps.h","if(propPursuitPayload&&adapted!=propPursuitParameters.end())",
         "if((!stockWorld||!p.sourceAttribute)&&propPursuitPayload&&adapted!=propPursuitParameters.end())")
    edit("CollisionBridge.h","struct StockEditorWalls {",'#include "StockCityCollision.h"\nstruct StockEditorWalls {')
    edit("CollisionBridge.h",'const auto ini=std::string(root)+"W2CMWPublic\\\\runtime.ini";',
         'const auto ini=std::string(root)+(stockReplacement?"ZL.World.Loader\\\\runtime.ini":"W2CMWPublic\\\\runtime.ini");')
    edit("CollisionBridge.h","static bool GroundContactDiagnosticPoint(const Vec3& point){return (",
         "static bool GroundContactDiagnosticPoint(const Vec3& point){return stockReplacement||(")
    edit("CollisionBridge.h","originalCollisionLists(self,flags&0x10);auto data=",
         "originalCollisionLists(self,stockReplacement?0u:(flags&0x10));auto data=")
    edit("CollisionBridge.h"," RayHit candidate{};float previousY=0;",
         """ // A native cached face can stay valid as the car leaves the cell it
 // came from. Resolve against the replacement BVH at the current X/Z so
 // a previously level face cannot hold the tyres above a descent.
 if(stockReplacement){reuse=0;cache=nullptr;}
 RayHit candidate{};float previousY=0;""")
    edit("CollisionBridge.h","bool traceContact=groundContactDiagnostics||groundLayerReuseCorrection;",
         "bool traceContact=stockReplacement||groundContactDiagnostics||groundLayerReuseCorrection;")
    edit("CollisionBridge.h","originalCollisionLists(self,flags);if(!(flags&4)","originalCollisionLists(self,flags);if(stockWorld)CityFloors(self,flags);if(!(flags&4)")
    edit("CollisionBridge.h","stockEditorWalls.erase(static_cast<BYTE*>(self)-76);","stockEditorWalls.erase(static_cast<BYTE*>(self)-76);barrierCaches.erase(static_cast<BYTE*>(self)-76);")
    edit("CollisionBridge.h"," Hook hooks[]={{0x789320",''' Hook hooks[]={
 {0x789CC0,reinterpret_cast<void*>(TraceContactGround),reinterpret_cast<void**>(&originalContactGround),{0x8B,0x44,0x24,0x10,0x53,0x55,0x8B,0x6C,0x24}},
 {0x778F80,reinterpret_cast<void*>(CityGround),reinterpret_cast<void**>(&stockGround),{0x81,0xEC,0xA8,0,0,0,0x55,0x8B,0xE9}},
 {0x786750,reinterpret_cast<void*>(CityDispatch),reinterpret_cast<void**>(&stockDispatch),{0x6A,0xFF,0x68,0x08,0x22,0x88,0,0x64,0xA1}},
 {0x779310,reinterpret_cast<void*>(CityRay),reinterpret_cast<void**>(&stockRay),{0x81,0xEC,0x80,0,0,0,0x55,0x8B,0xE9}},
 {0x789320''')
    edit("SourceMotions.h","static void LoadSourceEnvironmentDynamics(){try{",
         "static void LoadSourceEnvironmentDynamics(){try{\n if(stockWorld){AppendBayviewDynamics(envModels,envMotions);InterlockedExchange(&envMotionsReady,1);return;}")
    edit(n,"if(!source_mw_tolls::placements.empty()){renderStage=3;TickNativeProps();}",
         "if(stockWorld?sourceCarbonPursuit:!source_mw_tolls::placements.empty()){renderStage=3;TickNativeProps();}\n"
         " if(stockKantoProps)SnapshotKantoFixtureVisuals();")
    edit(n,"if(updateScene&&!editorStock&&W2MW_IsWorldActiveV1())","if(!stockWorld&&updateScene&&!editorStock&&W2MW_IsWorldActiveV1())")
    edit(n,'if(v2Lost)return;if(editorStock)nativeOriginalDraw(self,view,flags);__try{AmbientFlow();',
         'if(stockWorld&&!stockReplacement)nativeOriginalDraw(self,view,flags);if(v2Lost)return;if(editorStock)nativeOriginalDraw(self,view,flags);__try{AmbientFlow();')
    edit(n," TickWorldRadar();}"," if(!stockWorld)TickWorldRadar();}")
    edit(n,' QueryPerformanceFrequency(&frequency);',' stockWorld=UsesNativeRockport();\n QueryPerformanceFrequency(&frequency);')
    edit(n,"if(!SourceDeploymentAllowed()||!InstallLargeAddressPoolRanges())return;",'''if(CompetingWorldLoader()){Log("ZL_WORLD_REFUSED another world loader is installed");return;}
 if(stockWorld){InitializeRockport();return;}
 Log("ZL_WORLD_MODE_SELECTED mode=w2c");
 if(!SourceDeploymentAllowed()||!InstallLargeAddressPoolRanges())return;''')
    edit(n,"static void InitializeWorld(){",'#include "WorldMode.h"\nstatic void InitializeWorld(){')
    edit(n,'if(!root[0]||GetEnvironmentVariableA','if(stockWorld||!loaderActive||!root[0]||GetEnvironmentVariableA')
    edit("SourceLegacyDiscovery.h",'sourceDiscoverySelf=GetModuleHandleW(L"W2CMWPublic.asi");',
         '''if(!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
    reinterpret_cast<LPCSTR>(&InstallSourceLegacyDiscovery),&sourceDiscoverySelf))return false;''')
    edit("SourceNativeResources.h","static bool ActivateSourceTextureAliases(){",
         """// Stock replacement does not install W2C's legacy module discovery.
// Chain only the identified map lookup detour of the installed companion.
static bool StockMapCompanion(const BYTE* destination){
 if(!stockReplacement)return false;
 auto module=GetModuleHandleW(L"MWEventLoader.asi");
 if(!module||destination!=reinterpret_cast<const BYTE*>(module)+0x138F10)return false;
 WCHAR actual[MAX_PATH]{};
 const auto length=GetModuleFileNameW(module,actual,MAX_PATH);
 if(!length||length>=MAX_PATH)return false;
 try{
  const auto expected=std::filesystem::path(root)/"scripts"/"MWEventLoader.asi";
  if(!std::filesystem::equivalent(expected,actual))return false;
  w2v2disk::File file(expected);
  return file.size==8502272&&file.fullHash()=="c5e42880b7dc9f7f3deb1f0566dff189498eaf0494c60dbb9a6157a5a8173981";
 }catch(const std::exception&){return false;}
}
static bool ActivateSourceTextureAliases(){""")
    edit("SourceNativeResources.h","supported=SourceCompanionCaller(destination);",
         "supported=SourceCompanionCaller(destination)||StockMapCompanion(destination);")
    edit("StreamingUploads.h","""static bool LargerDx12Uploads(){
 static const bool enabled=[]{
  if(!GetPrivateProfileIntA("Streaming","DX12UploadBoost",1,Path("W2CMWv2.ini").c_str()))return false;
""","""static bool UsesDx12Transport(){
 static const bool enabled=[]{
""")
    edit("StreamingUploads.h","static double geometryWorkMs=0,textureWorkMs=0;",
         """static bool LargerDx12Uploads(){
 static const bool enabled=GetPrivateProfileIntA("Streaming","DX12UploadBoost",1,Path("W2CMWv2.ini").c_str())!=0;
 return enabled&&UsesDx12Transport();
}
static double geometryWorkMs=0,textureWorkMs=0;""")
    edit(n,'#include "TextureStreaming.h"',
         'static unsigned KantoTextureLimit(unsigned key);\n#include "TextureStreaming.h"')
    edit("TextureStreaming.h","""   if(next->data.panoramaMip&&layout.levels>1&&std::max(layout.width,layout.height)>=512){
""","""   const unsigned cap=KantoTextureLimit(next->data.hash);
   if(cap&&layout.levels>1&&std::max(layout.width,layout.height)>cap&&worldLogEnabled){
    static bool reported=false;
    if(!reported){reported=true;Log("KANTO_DX12_TEXTURE_BUDGET base=1024 detail=512 source_mips_preserved=1");}
   }
   while(layout.levels>1&&(cap?std::max(layout.width,layout.height)>cap:
         next->data.panoramaMip&&std::max(layout.width,layout.height)>=512)){
    next->data.panoramaMip=false;
""")
    edit("TextureStreaming.h","   if(FAILED(created)){\n",
         """   if(FAILED(created)){
    if(stockReplacement&&worldLogEnabled){
     static unsigned previousHash=0;
     if(previousHash!=next->data.hash){
      previousHash=next->data.hash;
      Log("ZL_TEXTURE_CREATE_REFUSED hash=%08X hr=%08X size=%ux%u",next->data.hash,
          unsigned(created),next->layout.width,next->layout.height);
     }
    }
""")
    edit(n,'static bool initialWorldHold=false;\n#include "PagedStreaming.h"',
         """static bool initialWorldHold=false;
static bool StockFastStartActive();
#include "PagedStreaming.h"
static bool StockFastStartActive(){
 if(!stockReplacementFastStart)return false;
 if(stockReplacementBeforeSpawn)return v2ResidentSections.size()<8;
 if(!stockReplacementFirstDrive)stockReplacementFirstDrive=GetTickCount();
 return v2ResidentSections.size()<12&&GetTickCount()-stockReplacementFirstDrive<5000;
}""")
    edit(n,"  auto env=envMaterials.find(hash);if(env!=envMaterials.end())add(env->second.mask);",
         """  auto env=envMaterials.find(hash);
  // KANTO can draw a complete diffuse surface while night masks stream in.
  // The shader already handles an unavailable mask and requests it only
  // on a projected draw with nonzero emission.
  if(env!=envMaterials.end()&&!(stockReplacementFastStart&&(MaterialOf(hash).flags&kantoMaterial)))
   add(env->second.mask);""")
    edit("PagedStreaming.h"," const auto maxBytes=boosted?1536ull*1024:1048576ull;",
         " const bool fastStart=StockFastStartActive();\n const auto maxBytes=fastStart?3ull*1048576:boosted?1536ull*1024:1048576ull;")
    edit("PagedStreaming.h"," UploadSlice slice(geometryWorkMs,boosted);",
         " UploadSlice slice(geometryWorkMs,boosted||fastStart);")
    edit("PagedStreaming.h","  if(v2UploadBytes+bytes>maxBytes||(!loading&&(boosted?slice.expired(1.0):Clock()-v2UploadStarted>=1.0))){",
         """  const bool timeBudget=fastStart?slice.expired(2.0):
      !loading&&(boosted?slice.expired(1.0):Clock()-v2UploadStarted>=1.0);
  if(v2UploadBytes+bytes>maxBytes||timeBudget){""")
    edit("TextureStreaming.h"," const bool boosted=!loading&&LargerDx12Uploads();\n const std::size_t limit=loading?4u*1048576u:boosted?512u*1024u:256u*1024u;\n const double milliseconds=loading?8.0:boosted?0.65:0.5;\n UploadSlice slice(textureWorkMs,boosted);",
         """ const bool fastStart=StockFastStartActive();
 const bool boosted=!loading&&LargerDx12Uploads();
 const std::size_t limit=loading||fastStart?4u*1048576u:boosted?512u*1024u:256u*1024u;
 const double milliseconds=fastStart?4.0:loading?8.0:boosted?0.65:0.5;
 UploadSlice slice(textureWorkMs,boosted||fastStart);""")
    edit("TextureStreaming.h","       (boosted?!slice.expired(milliseconds):Clock()-v2TextureUploadStarted<milliseconds)){",
         "       (boosted||fastStart?!slice.expired(milliseconds):Clock()-v2TextureUploadStarted<milliseconds)){")
    edit(n," else if(!initialScenePlan.count)NativeSceneFocus(cameraPosition);",
         """ else if(!initialScenePlan.count)NativeSceneFocus(cameraPosition);
 if(stockReplacement&&flow==6)PrepareStockReplacementResume();
 if(stockReplacementFastStart&&stockReplacementSpawn){
  const auto& start=*stockReplacementSpawn;
  cameraPosition={start.z,-start.x,start.y};
 }""")
    configure_replacement_maps(native,edit)
    edit(n," if(!stockWorld||stockReplacement)TickWorldRadar();}",
         """ if(stockReplacementFastStart&&stockReplacementSpawn&&InitialGameFlow()<6&&StockFastStartActive()){
  const auto& start=*stockReplacementSpawn;
  cameraPosition={start.z,-start.x,start.y};
  device=*reinterpret_cast<IDirect3DDevice9**>(0x982BDC);
  if(device){Select();Pump(true);}
 }
 if(!stockWorld||stockReplacement)TickWorldRadar();}""")
    edit(n," if(stockWorld&&mainView)UpdateStockCityView(passPosition);",
         """ if(stockWorld&&mainView)UpdateStockCityView(passPosition);
 if(stockReplacement&&mainView&&!envDepthPass&&flow==6&&device){
  static unsigned reported=0;
  const unsigned drawable=unsigned(v2ResidentSections.size());
  const unsigned milestone=drawable>=12?12u:drawable?1u:0u;
  if(milestone>reported){
   reported=milestone;
   Log("ZL_OPENING_VISIBLE milestone=%u drawable=%u texture_mb=%.2f fast=%u",
       milestone,drawable,double(textureResident)/1048576.0,stockReplacementFastStart);
  }
 }""")
    configure_kanto_surface(native,edit)
