"""Build the ZL adapter in a private copy of the optimized W2C source tree."""
import argparse
import shutil
import subprocess
from pathlib import Path


def insert(folder, file, anchor, addition, *, before=False):
    path = folder / file
    source = path.read_text(encoding="utf-8")
    if source.count(anchor) != 1:
        raise ValueError(f"Expected optimized runtime anchor in {file}: {anchor}")
    path.write_text(source.replace(anchor, addition + anchor if before else anchor + addition), encoding="utf-8")


def enable_bayview_lights(native):
    shutil.copyfile(Path(__file__).with_name("BayviewLights.h"),native/"BayviewLights.h")
    shutil.copyfile(Path(__file__).with_name("BayviewVisibility.h"),native/"BayviewVisibility.h")
    insert(native,"SourceEnvironment.h","static void LoadSourceEnvironment()", '#include "BayviewLights.h"\n#include "BayviewVisibility.h"\n',before=True)
    insert(native,"SourceEnvironment.h",' Log("SOURCE_ENVIRONMENT lights='," LoadBayviewLights();LoadBayviewVisibility();\n",before=True)
    insert(native,"NativeLoader.cpp","if(updateScene&&(!editorStock||stockAssemblyDraw))SetTerrainMainCamera","if(mainView)UpdateBayviewVisibility(passPosition);\n ",before=True)
    insert(native,"PagedRender.h","  if(!section.page||!section.vb)continue;","\n  if(!BayviewSectionVisible(id))continue;")
    insert(native,"NativeLoader.cpp","static void ApplyPublicDayCeilingLights(",
           "static void AssignBayviewLights(Vec3,Vec3,std::array<unsigned,8>&);\n",before=True)
    insert(native,"PagedStreaming.h","   ApplyPublicDayCeilingLights(draw.minimum,draw.maximum,draw.lights.day);",
           "\n   if(store==zlAssemblyStore)AssignBayviewLights(draw.minimum,draw.maximum,draw.lights.night);")


def enable_bayview(native):
    enable_bayview_lights(native)
    shutil.copyfile(Path(__file__).with_name("SourcePropVault.h"),native/"SourcePropVault.h")
    insert(native,"SourcePublicPursuitVault.h","static bool InstallSourcePublicPursuitVault()", '#include "SourcePropVault.h"\n',before=True)
    insert(native,"SourcePublicPursuitVault.h","  sourceCarbonPursuit=true;",
           '  if(zlAssemblyStore&&zlAssemblyStore->bundle().find(62,"native-vault/prop-attributes.bin"))StageSourcePropVault(bundle.read(*entry));\n',before=True)
    shutil.copyfile(Path(__file__).with_name("SourcePropPose.h"),native/"SourcePropPose.h")
    prop_file=native/"NativeProps.h"
    source=prop_file.read_text(encoding="utf-8")
    for old,new in (
        ("struct NativeProp {","static std::set<unsigned> sourcePropAttributes;\nstruct NativeProp {"),
        ("bool portableBoard=false;","unsigned sourceAttribute=0;bool portableBoard=false;"),
        ("if(p.portableBoard&&p.sim&&boardDt>0)","if(p.portableBoard&&!p.sourceAttribute&&p.sim&&boardDt>0)"),
        ("auto resource=reinterpret_cast", "if(p.sourceAttribute)param=p.sourceAttribute;\n auto resource=reinterpret_cast"),
        ("static void DrawUcPropVisuals(", '#include "SourcePropPose.h"\nstatic void DrawUcPropVisuals('),
        ("matrix=EnvironmentMultiply(matrix,PropDelta(p->initial,p->last));","matrix=SourcePropPose(matrix,p->initial,p->last);"),
        ("if(result){selected->nativeTouched=true;","if(result){const bool firstSourceContact=selected->authored&&!selected->nativeTouched;selected->nativeTouched=true;"),
        ("selected->initial=selected->last;Log(", "if(!selected->authored)selected->initial=selected->last;Log("),
        ("SimMatrix(result,selected->last);if(params->virgin)", "SimMatrix(result,selected->last);if(firstSourceContact)selected->initial=selected->last;if(params->virgin)")):
        if source.count(old)!=1:raise ValueError("Unexpected MW native prop pose")
        source=source.replace(old,new)
    prop_file.write_text(source,encoding="utf-8")
    insert(native,"NativeProps.h","if(p.portableBoard&&!p.sourceAttribute&&p.sim&&boardDt>0)",
           '''if(worldLogEnabled&&p.sourceAttribute&&p.sim&&boardTick>=p.boardSample+250){
   p.boardSample=DWORD(boardTick);auto* body=static_cast<NFSPluginSDK::MW05::ISimable*>(p.sim)->GetRigidBody();
   if(body){const auto& spin=body->GetAngularVelocity();Log("SOURCE_PROP_MOTION id=%u profile=%08X kg=%.3f speed=%.3f spin=%.3f",
     p.id,p.sourceAttribute,body->GetMass(),body->GetSpeed(),std::hypot(spin.x,spin.y,spin.z));}
  }
  ''',before=True)
    shutil.copyfile(Path(__file__).with_name("BayviewDynamics.h"),native/"BayviewDynamics.h")
    shutil.copyfile(Path(__file__).with_name("BayviewPanorama.h"),native/"BayviewPanorama.h")
    shutil.copyfile(Path(__file__).with_name("BayviewRoadOverlay.h"),native/"BayviewRoadOverlay.h")
    insert(native,"PagedInitialization.h",'#include "TriCityBayTrial.h"','#include "BayviewRoadOverlay.h"\n',before=True)
    for header,digest in (("TriCityBayTrial.h","roadMasterSha"),("WorldUnitedTrial.h","road")):
        path=native/header
        contents=path.read_text(encoding="utf-8")
        old="master.size<=16*MiB&&master.fullHash()=="+digest
        if contents.count(old)!=1:raise ValueError("Unexpected W2C road master verifier")
        path.write_text(contents.replace(old,f"BayviewRoadMasterMatches(master,{digest})"),encoding="utf-8")
    insert(native,"NativeLoader.cpp","#include <windows.h>","\n#include <bitset>")
    insert(native,"NativeLoader.cpp",'#include "CoastalLodDraw.h"','\n#include "BayviewPanorama.h"')
    insert(native,"NativeLoader.cpp","const RenderFrustum frustum(clip);auto pageStats=DrawPagedTerrain",
           "if(atmosphereView&&(environment||(!envDepthPass&&environmentInstalled)))DrawBayviewPanorama(passPosition,clip,projection,environment);\n ",before=True)
    path=native/"EnvironmentDynamics.h"
    contents=path.read_text(encoding="utf-8")
    for before,after in (
        ("bool shaded,const EnvironmentMeshLights& noLights){","bool shaded,const EnvironmentMeshLights& noLights,unsigned* submitted=nullptr){"),
        ("device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,m.firstVertex,0,m.vertexCount,m.firstIndex,m.indexCount/3);",
         "auto hr=device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,m.firstVertex,0,m.vertexCount,m.firstIndex,m.indexCount/3);if(submitted&&SUCCEEDED(hr))*submitted+=m.indexCount/3;")):
        if contents.count(before)!=1:raise ValueError("Unexpected environment model renderer")
        contents=contents.replace(before,after)
    path.write_text(contents,encoding="utf-8")
    insert(native,"SourceMotions.h","#pragma once",'\n#include "BayviewDynamics.h"')
    insert(native,"SourceMotions.h","envMotions=std::move(motions);",
           'AppendBayviewDynamics(models,motions);\n ',before=True)
    props=native/"SourceProps.h"
    contents=props.read_text(encoding="utf-8")
    for old,new in (
        ("const unsigned count=r32(rows,4),templates=r32(bank,4);",
         '''const unsigned count=r32(rows,4),templates=r32(bank,4);
   B profileKeys;
   if(bayview)if(auto attr=addon.find(61,"native/bayview-prop-attributes")){
    profileKeys=addon.read(*attr);
    need(profileKeys.size()==8+U(count)*4&&r32(profileKeys,0)==1&&r32(profileKeys,4)==count,"source prop attribute count");
   }'''),
        ("memcpy(prop->record,rows.data()+at+4,28);",
         '''memcpy(prop->record,rows.data()+at+4,28);
    if(!profileKeys.empty())prop->sourceAttribute=r32(profileKeys,8+size_t(i)*4);
    else if(prop->portableBoard&&!sourcePropAttributes.empty())
     prop->sourceAttribute=reinterpret_cast<unsigned(__cdecl*)(const char*)>(0x5CC240)("zl_uc_068ac57b");
    if(prop->sourceAttribute){
     need(sourcePropAttributes.count(prop->sourceAttribute),"source prop physics identity");
     memcpy(prop->record+40,&prop->sourceAttribute,4);
    }'''),
        ("if(sourceCarbonPursuit&&triCityBayStore){\n  const auto& addon=triCityBayStore->bundle();",
         "for(auto* store:{triCityBayStore.get(),zlAssemblyStore}){\n"
         "  if(!sourceCarbonPursuit||!store)continue;\n  const bool bayview=store==zlAssemblyStore;\n"
         "  const auto& addon=store->bundle();"),
        ('addon.find(61,"native/uc-prop-placements")','addon.find(61,bayview?"native/bayview-prop-placements":"native/uc-prop-placements")'),
        ('addon.find(61,"native/uc-prop-visuals")','addon.find(61,bayview?"native/bayview-prop-visuals":"native/uc-prop-visuals")'),
        ("ucPropVisuals=std::move(stagedVisuals);","ucPropVisuals.merge(stagedVisuals);"),
        ('Log("TRICITY_NATIVE_PROPS count=%u",count)', 'Log(bayview?"BAYVIEW_NATIVE_PROPS count=%u":"TRICITY_NATIVE_PROPS count=%u",count)')):
        if contents.count(old)!=1:raise ValueError("Unexpected native scenery catalog")
        contents=contents.replace(old,new)
    props.write_text(contents,encoding="utf-8")
    insert(native,"NativeLoader.cpp","#include <windows.h>","\n#define ZL_W2C_BAYVIEW 1\n")
    insert(native,"PagedTypes.h","static std::string zlAssemblyMaterialSha;",
           "\nstatic std::optional<std::array<float,3>> bayviewSafehouse;\nstatic std::array<float,2> bayviewForward{0,1};")
    path=native/"TriCityBayRegion.h"
    source=path.read_text(encoding="utf-8")
    changes=[
        ("!driving||!triCityBayStore||", "!driving||(!triCityBayStore&&!bayviewSafehouse)||"),
        ("if(hasReturn){target=returnPoint;heading=returnOrientation;hasReturn=false;}", """
 static bool visitedBayview=false;
 if(bayviewSafehouse&&!visitedBayview&&(hasReturn||!triCityBayStore)){
  if(!hasReturn){returnPoint=body->GetPosition();body->GetMatrix4(returnOrientation);hasReturn=true;}
  for(unsigned i=0;i<3;++i)xyz[i]=(*bayviewSafehouse)[i];
  auto m=reinterpret_cast<float*>(&heading);
  m[0]=m[10]=bayviewForward[1];m[2]=-bayviewForward[0];m[8]=bayviewForward[0];m[5]=m[15]=1;
  visitedBayview=true;
  if(worldLogEnabled)Log("BAYVIEW_SAFEHOUSE_WARP target=%.2f,%.2f,%.2f",xyz[0],xyz[1],xyz[2]);
 }
 else if(hasReturn){target=returnPoint;heading=returnOrientation;hasReturn=false;visitedBayview=false;}""")]
    for old,new in changes:
        if source.count(old)!=1:
            raise ValueError("Unexpected W2C teleport implementation")
        source=source.replace(old,new)
    path.write_text(source,encoding="utf-8")


def build(source, output, msbuild, d3dx, public_addon=False, stock_rockport=False, toolset=None,
          third_party=None, dry_run=False):
    shutil.copytree(source, output)
    project = output / "runtime/game-mw13"
    native = project / "ported"
    shutil.copyfile(Path(__file__).with_name("ZlAssemblies.h"), native / "ZlAssemblies.h")
    insert(native, "PagedTypes.h", "static std::unique_ptr<w2source::SourceStore> worldUnitedStore;",
           "\nstatic std::unique_ptr<w2source::SourceStore> zlOwnedAssemblyStore;\n"
           "static w2source::SourceStore* zlAssemblyStore=nullptr;\n"
           "static w2v2disk::B zlAssemblyMaterials;\nstatic std::string zlAssemblyMaterialSha;")
    insert(native, "PagedInitialization.h", "static bool V2InitializePacks()", '#include "ZlAssemblies.h"\n', before=True)
    insert(native, "PagedInitialization.h", "LoadTriCityBayTrial(bytes);LoadWorldUnitedTrial(bytes);", "\n LoadZlAssembly(bytes);")
    insert(native, "PagedInitialization.h", "InstallWorldUnitedMaterials();", "\n InstallZlAssemblyMaterials();")
    insert(native, "NativeLoader.cpp", 'w2v2disk::need(entry!=nullptr,"texture absent from approved source generation");',
           "if(!entry&&zlAssemblyStore){store=zlAssemblyStore;entry=store->texture(id);}\n   ", before=True)
    insert(native, "PagedStreaming.h", "const auto& entry=store->page(id);",
           "if(zlAssemblyStore&&zlAssemblyStore->pages().count(id))store=zlAssemblyStore;\n ", before=True)
    insert(native, "PagedStreaming.h", "if(store==worldUnitedStore.get())",
           'if(store==zlAssemblyStore)w2v2disk::need(summary.bankSha==zlAssemblyMaterialSha,"ZL assembly page material identity");\n  ', before=True)
    insert(native, "TerrainVisibility.h", "if(worldUnitedStore&&worldUnitedStore->pages().count(id))return true;",
           "\n if(zlAssemblyStore&&zlAssemblyStore->pages().count(id))return true;")
    draw = "device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,batch->vertices,first,count/3);"
    path = native / "PagedRender.h"
    source_text = path.read_text(encoding="utf-8")
    if source_text.count(draw) != 1:
        raise ValueError("Expected indexed terrain draw")
    path.write_text(source_text.replace(draw, "const auto submitted=" + draw +
        "\n   static bool zlDrawObserved=false;"
        "\n   if(!zlDrawObserved&&!envDepthPass&&!envRoadReflectionPass&&zlAssemblyStore&&"
        "zlAssemblyStore->pages().count(id)&&SUCCEEDED(submitted)){"
        "\n    zlDrawObserved=true;Log(\"ZL_ASSEMBLY_DRAW_ACTIVE section=%u triangles=%u\",id,count/3);"
        "\n   }"), encoding="utf-8")
    enable_bayview(native)
    if not public_addon:
        from build_stock_loader import configure
        configure(native)
    target="ZL.StockRockport" if stock_rockport else "W2CMWPublic" if public_addon else "ZL.World.Loader"
    project_file = project / "W2CMWv2.vcxproj"
    text = project_file.read_text(encoding="utf-8")
    for old, new in (("$(Workspace)World2MW\\reference\\deps\\d3dx\\build\\native\\include", "$(D3DXInclude)"),
                     ("$(Workspace)NFSMWNativeFreeRoamRacers\\third_party", "$(ThirdPartyRoot)")):
        if old in text:
            text = text.replace(old, new)
    project_file.write_text(text, encoding="utf-8")
    if dry_run:
        print(output)
        return
    arguments = [str(msbuild), str(project_file), "/m", "/nologo", "/v:minimal",
                 "/p:Configuration=Release", "/p:Platform=Win32", "/p:W2CPublic=true",
                 f"/p:TargetName={target}", f"/p:D3DXInclude={d3dx}"]
    if toolset:
        arguments.append(f"/p:PlatformToolset={toolset}")
    if third_party:
        arguments.append(f"/p:ThirdPartyRoot={third_party}")
    subprocess.run(arguments, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--public-addon",action="store_true",help="Build the W2CMWPublic runtime with the optional Bayview mount")
    parser.add_argument("--stock-rockport",action="store_true")
    parser.add_argument("--toolset",default=None,help="Override the Visual C++ platform toolset used to build the runtime")
    parser.add_argument("--third-party",default=None,help="Directory that holds NFSPluginSDK and minhook")
    parser.add_argument("--dry-run",action="store_true",help="Apply the source patches and stop before MSBuild")
    for name in ("source", "output", "msbuild", "d3dx"):
        parser.add_argument(name, type=Path)
    build(**vars(parser.parse_args()))
