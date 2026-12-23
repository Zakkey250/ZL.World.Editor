"""Attach an authored map to the existing native TPK and roaming radar paths."""
from pathlib import Path
import shutil


def configure_replacement_maps(native, edit):
    shutil.copyfile(Path(__file__).with_name("ReplacementMaps.h"), native / "ReplacementMaps.h")
    edit("WorldMode.h", "static void InitializeRockport(){",
         '#include "ReplacementMaps.h"\nstatic void InitializeRockport(){')
    edit("NativeLoader.cpp", "if(!stockWorld)TickWorldRadar();",
         "if(!stockWorld||stockReplacement)TickWorldRadar();")
    # Keep the original resource loader guards, database publication ordering,
    # and texture alias hook. Only the pack registration is world-specific.
    header = "SourceNativeResources.h"
    edit(header, "static bool InstallSourceNativeResources(){try{",
         "static void RegisterReplacementMaps();\nstatic bool InstallSourceNativeResources(){try{")
    start = '#ifdef W2C_PUBLIC_BUILD\n const std::string nativeDir='
    edit(header, start, " if(stockReplacement){RegisterReplacementMaps();}else{\n" + start)
    site = " auto site=reinterpret_cast<BYTE*>(0x666127);"
    edit(header, site, " }\n" + site)
