"""Install the opt-in KANTO stock-replacement shaders in a private build."""
from pathlib import Path
import shutil
import subprocess


def build_kanto_surface(native, compiler):
    source = Path(__file__).with_name("KantoSurface.hlsl")
    for stock in (False, True):
        for suffix in ("", "Visibility"):
            entry = "KantoSurface" + suffix
            name = ("KantoStock" if stock else "KantoSurface") + suffix
            defines = ["/D", "KANTO_STOCK=1"] if stock else []
            subprocess.run([compiler, "/nologo", "/T", "ps_3_0", "/E", entry,
                            "/O3", "/WX", *defines, "/I", native,
                            "/Fh", native / (name + ".generated.h"),
                            "/Vn", name + "Code", source], check=True)


def configure_kanto_surface(native, edit):
    shutil.copyfile(Path(__file__).with_name("KantoSurface.h"), native / "KantoSurface.h")
    edit("NativeLoader.cpp", "constexpr unsigned ucSignLetteringFlag",
         "constexpr unsigned kantoMaterial=0x10000000u;\nconstexpr unsigned ucSignLetteringFlag")
    edit("NativeLoader.cpp", "if(MaterialOf(hash).usage!=1)return 0;",
         "if(MaterialOf(hash).usage!=1)return 0;\n if(MaterialOf(hash).flags&kantoMaterial)return 107;")
    edit("StockCity.h", "  InstallZlAssemblyMaterials();",
         "  InstallZlAssemblyMaterials();\n  SelectKantoWorld();")
    env = "Environment.h"
    edit(env, "static bool InitEnvironmentShaders(){",
         '#include "KantoSurface.h"\nstatic bool InitEnvironmentShaders(){')
    edit(env, "if(envCompiled)return envVS&&envPS;envCompiled=true;",
         """if(envCompiled)return envVS&&envPS&&envDecl;envCompiled=true;
 if(kantoWorld){
  kantoStock=!GetModuleHandleA("SunSet.asi");
  Log("KANTO_SHADER mode=%s",kantoStock?(kantoNight?"stock-night":"stock-day"):"SunSet");
 }""")
    edit(env, "reinterpret_cast<const DWORD*>(envShaderPS),&envPS",
         "reinterpret_cast<const DWORD*>(KantoShaderBytes(false,envShaderPS)),&envPS")
    edit("PagedRender.h", "reinterpret_cast<const DWORD*>(envShaderPSVisibility),&color",
         "reinterpret_cast<const DWORD*>(KantoShaderBytes(true,envShaderPSVisibility)),&color")
    # The original loader requires live SunSet uniforms before shader creation.
    # A stock replacement can supply its own lighting and uses an LDR target.
    edit(env, "envAvailable=ReadSunSetUniforms();",
         """if(kantoWorld&&!InitEnvironmentShaders())return false;
 envAvailable=kantoStock?ReadKantoStockLight():ReadSunSetUniforms();""")
    edit(env, "triCityOutdoorDaylight=0.f;\n if(envAvailable){",
         "triCityOutdoorDaylight=0.f;\n if(envAvailable&&!kantoStock){")
    edit(env, "if(!envDepthPass){BindEnvironmentRoad();BindEnvironmentShadow();}",
         """if(!envDepthPass){
 if(!kantoStock){BindEnvironmentRoad();BindEnvironmentShadow();}
 if(kantoWorld)BeginKantoSurface();
}""")
    edit(env, "const auto material=MaterialOf(hash);\n const float brightness=",
         "const auto material=MaterialOf(hash);\n if(kantoWorld)BindKantoSurface(material,m);\n const float brightness=")
    edit(env, "const bool roadMaterial=EnvironmentRoadMaterial(hash)||",
         "const bool roadMaterial=(kantoWorld&&(material.flags&kantoRoad))||EnvironmentRoadMaterial(hash)||")
    edit("PagedRender.h", " bindShader(1.f,false);\n if(windowClipSet)",
         " bindShader(1.f,false);\n if(kantoWorld&&!envDepthPass)device->SetTexture(7,nullptr);\n if(windowClipSet)")
