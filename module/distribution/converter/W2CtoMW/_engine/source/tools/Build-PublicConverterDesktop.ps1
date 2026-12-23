param([switch]$ReuseSourceCompiler,[string]$BuildRoot,[string]$CurrentReleaseProfile,[string]$CurrentRuntimeRoot,[string]$CurrentArtRoot,[switch]$DistributionBuild,[string]$PythonExecutable)

$ErrorActionPreference='Stop'
$project=Split-Path $PSScriptRoot
$desktop=Join-Path $project 'public-converter'
$toolchain=Join-Path $project 'evidence/public-converter-2.0.0/desktop-build'
$build=if($BuildRoot){$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildRoot)}else{$toolchain}
New-Item -ItemType Directory -Path $build -Force | Out-Null
$python=if($PythonExecutable){(Resolve-Path -LiteralPath $PythonExecutable).Path}else{Join-Path $toolchain 'clean-env/Scripts/python.exe'}
if(!(Test-Path -LiteralPath $python -PathType Leaf)){
    python -m venv (Join-Path $toolchain 'clean-env')
    if($LASTEXITCODE){throw 'Unable to create the converter build environment'}
}
if(!$BuildRoot){
    & $python -m pip install --disable-pip-version-check 'pyinstaller==6.22.3' 'numpy==2.4.3' 'scipy==1.18.1' 'Pillow==12.1.1' 'PyYAML==6.0.3' 'lz4==4.4.5' 'pefile==2024.8.26' 'unicorn==2.1.4'
    if($LASTEXITCODE){throw 'Unable to install the converter build dependencies'}
}
if($CurrentReleaseProfile){
    & $python -c "from importlib.metadata import version; assert version('pyzipper') == '0.4.0' and version('pycryptodomex') == '3.23.0'" 2>$null
    if($LASTEXITCODE){
        & $python -m pip install --disable-pip-version-check 'pyzipper==0.4.0' 'pycryptodomex==3.23.0'
        if($LASTEXITCODE){throw 'Unable to install the ModPackager archive reader dependencies'}
    }
}

$sourceDir=Join-Path $build 'source-compiler'
if($ReuseSourceCompiler -and !(Test-Path -LiteralPath (Join-Path $sourceDir 'SourceWorld.exe') -PathType Leaf)){
    $sourceDir=Join-Path $toolchain 'source-compiler'
}
if(!$ReuseSourceCompiler){
    & dotnet publish (Join-Path $project 'compiler/source-world/SourceWorld.csproj') -c Release -r win-x64 --self-contained true -o $sourceDir /p:PublishSingleFile=true /p:DebugType=None /p:DebugSymbols=false /nodeReuse:false
    if($LASTEXITCODE){throw 'Unable to build the independent source importer'}
}
$importer=Join-Path $sourceDir 'SourceWorld.exe'
if($CurrentReleaseProfile){
    $probe=Join-Path $build 'united-importer-probe.json'
    [IO.File]::WriteAllText($probe,'{"models":[],"textures":[]}')
    & $python -c 'import subprocess,sys; result=subprocess.run([sys.argv[1],"world-united-assets",sys.argv[2]],input=bytes(4),capture_output=True); sys.exit(0 if result.returncode==0 and result.stdout==b"" else 1)' $importer $probe
    if($LASTEXITCODE){throw "The RC7 source compiler lacks the United asset import command: $importer"}
}
$vaultDir=Join-Path $(if($BuildRoot){$toolchain}else{$build}) 'vault-compiler'
if(!$BuildRoot){
    & dotnet publish (Join-Path $project 'compiler/public-vault/PublicVault.csproj') -c Release -o $vaultDir /p:PublishSingleFile=true /p:DebugType=None /p:DebugSymbols=false /nodeReuse:false
    if($LASTEXITCODE){throw 'Unable to build the public vault helper'}
}
$vault=Join-Path $vaultDir 'PublicVault.exe'
$repacker=Join-Path $project 'compiler/native/bin/W2CMWv2Repack.exe'
$rules=Join-Path $desktop 'rules.json'
$commonScenery=Join-Path $desktop 'rc7-common-scenery.json'
$routeRepairs=Join-Path $desktop 'rc7-route-repairs.json'
$unitedScenery=Join-Path $desktop 'rc7-united-scenery.json.z'
$geometryBaker=Join-Path $project 'evidence/rc7-20261202/BakeRc7Geometry.exe'
$nativeRecipes=Join-Path $desktop 'rc7-native'
$rollbackDir=Join-Path $build 'rollback'
$rollback=Join-Path $rollbackDir 'W2CMW-Rollback.exe'
# NumPy, SciPy and Pillow can discover these optional packages if the build
# interpreter also serves other projects. The converter needs none of them.
$optionalDependencies=@('cv2','fsspec','IPython','matplotlib','onnxruntime','pandas',
    'sympy','tensorflow','torch','torchaudio','torchvision','transformers')
$rollbackArgs=@(
    '--noconfirm','--noupx','--onefile','--windowed','--name','W2CMW-Rollback',
    '--distpath',$rollbackDir,'--workpath',(Join-Path $build 'pyinstaller-rollback'),'--specpath',$build,
    '--exclude-module','build_world','--exclude-module','pursuit','--exclude-module','rc7_ocean',
    '--add-data',"$rules;.",'--add-data',"$desktop/catalog.json;.",
    '--add-data',"$desktop/translations.json;."
)
foreach($module in $optionalDependencies){$rollbackArgs+=@('--exclude-module',$module)}
if($CurrentReleaseProfile -and !$DistributionBuild){
    $rollbackArgs+=@('--add-data',"$CurrentReleaseProfile;.")
}
& $python -m PyInstaller @rollbackArgs (Join-Path $desktop 'rollback_app.py')
if($LASTEXITCODE){throw 'Unable to build the standalone rollback executable'}
$identity=Join-Path $build 'compiler-identity.json'
$rows=@{}
foreach($path in @($repacker,$importer,$vault,$rules,$commonScenery,$routeRepairs,(Join-Path $desktop 'rc7_route_repairs.py'),
    (Join-Path $desktop 'catalog.json'),(Join-Path $desktop 'build_world.py'),
    (Join-Path $desktop 'install.py'),(Join-Path $desktop 'preflight.py'),(Join-Path $desktop 'desktop.py'),
    (Join-Path $desktop 'convert.py'),(Join-Path $desktop 'package_layout.py'),
    (Join-Path $desktop 'pursuit.py'),(Join-Path $desktop 'pursuit_exports.py'),
    (Join-Path $desktop 'carbon_sequences.py'),(Join-Path $desktop 'palmont_districts.py'),
    (Join-Path $desktop 'public_night_materials.py'),(Join-Path $desktop 'public_world_effects.py'),
    (Join-Path $desktop 'converter_locale.py'),(Join-Path $desktop 'translations.json'),(Join-Path $desktop 'rollback_app.py'),
    (Join-Path $desktop 'public_city_coverage.py'),
    (Join-Path $project 'compiler/source-runtime/attributes_compile.py'),
    (Join-Path $project 'compiler/source-runtime/prop_compile.py'),
    (Join-Path $project 'compiler/source-runtime/sequence_plan.py'),
    (Join-Path $project 'compiler/source-runtime/sequences_compile.py'),
    (Join-Path $project 'compiler/source-runtime/mw_prop_fallback.py'),
    (Join-Path $project 'compiler/source-runtime/native_utilities.py'),
    (Join-Path $project 'compiler/source-runtime/native_sky.py'),
    (Join-Path $project 'compiler/source-runtime/bundle.py'),
    (Join-Path $project 'compiler/source-runtime/compile_world_united_mesh.py'),
    (Join-Path $project 'compiler/source-runtime/tri_city_connection.py'),
    (Join-Path $project 'compiler/source-runtime/san_juan_map.py'),
    (Join-Path $project 'compiler/source-runtime/world_united_scenery.py'),
    (Join-Path $desktop 'rebind_component_world.py'),
    (Join-Path $desktop 'rc7_carbon_pack.py'),(Join-Path $desktop 'rc7_united.py'),
    (Join-Path $desktop 'rc7_saved_scenery.py'),
    (Join-Path $desktop 'rc7_native_world.py'),(Join-Path $desktop 'rc7_layout.py'),
    (Join-Path $desktop 'rc7_bridge_scenery.py'),
    (Join-Path $desktop 'rc7_connector_scenery.py'),(Join-Path $desktop 'rc7_coastal_lod.py'),
    (Join-Path $desktop 'rc7_viaduct.py'),
    (Join-Path $desktop 'rc7_san_juan_scenery.py'),
    (Join-Path $desktop 'rc7_collision_layout.py'),
    (Join-Path $desktop 'rc7_atmosphere.py'),
    (Join-Path $desktop 'rc7_bridge_map.py'),
    (Join-Path $desktop 'rc7_ocean.py'),
    (Join-Path $project 'compiler/source-runtime/tri_city_map.py'),
    (Join-Path $project 'compiler/source-runtime/native_textures.py'),
    (Join-Path $project 'compiler/source-runtime/barriers_compile.py'),
    (Join-Path $project 'compiler/source-runtime/collision_compile.py'),
    (Join-Path $project 'compiler/source-runtime/sequences_compile.py'),
    (Join-Path $project 'compiler/source-runtime/toll_compile.py'),
    (Join-Path $project 'compiler/source-runtime/terrain_compile.py'))){
    $rows[(Split-Path $path -Leaf)]=(Get-FileHash -LiteralPath $path).Hash
}
if($CurrentReleaseProfile){
    $nativeFiles=Get-ChildItem -LiteralPath $nativeRecipes -File
    foreach($path in @($unitedScenery,$geometryBaker)+@($nativeFiles.FullName)){
        $rows[(Split-Path $path -Leaf)]=(Get-FileHash -LiteralPath $path).Hash
    }
}
$rows | ConvertTo-Json | Set-Content -LiteralPath $identity -Encoding utf8

$data=@(
    "$desktop/catalog.json;.", "$desktop/translations.json;.", "$rules;.", "$identity;.", "$commonScenery;.", "$routeRepairs;.",
    "$desktop/assets/radio-selected.png;assets", "$desktop/assets/radio-unselected.png;assets",
    "$desktop/presets/SunSet/Config.yml;presets/SunSet",
    "$repacker;bin", "$importer;bin", "$vault;bin", "$rollback;bin"
)
if($CurrentReleaseProfile){
    if(!$CurrentRuntimeRoot -or !$CurrentArtRoot -or (Split-Path $CurrentReleaseProfile -Leaf) -ne 'rc7-current.json'){
        throw 'The RC7 profile requires rc7-current.json, verified runtime inputs and the supplied GUI images'
    }
    $data+=@("$desktop/rc7-source-profiles.json;.", "$desktop/CREDITS.md;.",
             "$desktop/rc7-surface-names.json;.", "$desktop/united-road-selection.json;.",
             "$unitedScenery;.", "$geometryBaker;bin", "$nativeRecipes;rc7-native",
             "$CurrentRuntimeRoot/standard/W2CMWPublic.asi;bin")
    $atmosphere=Join-Path (Split-Path $project) 'W2CMWAtmosphere'
    $data+="$atmosphere/W2CMWAtmosphere.ini;assets/atmosphere"
    if(!$DistributionBuild){
        $data+="$CurrentReleaseProfile;."
    }
    foreach($edition in 'standard','united'){
        foreach($module in 'W2CMWPublic.asi','W2CMWAtmosphere.asi'){
            $data+="${CurrentRuntimeRoot}/${edition}/${module};bin/rc7/${edition}"
        }
    }
    foreach($name in 'header.png','W2C map.png','World United map.png'){
        $data+="$CurrentArtRoot/$name;assets/rc7"
    }
}else{
    $data+=@("$desktop/bin/W2CMWPublic.asi;bin", "$desktop/assets/world-city-coverage.w2g;assets")
}
$args=@(
    '--noconfirm','--noupx','--onedir','--windowed','--name','W2C-to-MW-Converter',
    '--distpath',(Join-Path $build 'portable'),'--workpath',(Join-Path $build 'pyinstaller-clean'),'--specpath',$build,
    '--paths',(Join-Path $project 'compiler/source-runtime'),'--paths',(Join-Path $project 'compiler/source-world'),
    '--paths',$PSScriptRoot,'--exclude-module','curve_oracle',
    '--exclude-module','native_string_hash'
)
if($CurrentReleaseProfile){$args+=@('--collect-binaries','Cryptodome')}
foreach($module in $optionalDependencies){$args+=@('--exclude-module',$module)}
foreach($entry in $data){$args+=@('--add-data',$entry)}
& $python -m PyInstaller @args (Join-Path $desktop 'desktop.py')
if($LASTEXITCODE){throw 'Unable to build the portable converter'}
& $python (Join-Path $PSScriptRoot 'build_public_camera_decoder.py') (Join-Path $toolchain 'python-3.12.9-embed-amd64.zip') (Join-Path $build 'portable/W2C-to-MW-Converter/_internal/camera-decoder')
if($LASTEXITCODE){throw 'Unable to stage the isolated camera decoder'}
