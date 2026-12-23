# W2CtoMW β 0.1.0 Patch Notes

W2C to MW Converter moves from 2.0.0 RC6.1 to W2CtoMW β 0.1.0. Built on W2C 2.0.0, this release updates the connection between Tri-City Bay and Rockport, along with maps, facilities, and lighting. You can choose whether to include World United when converting.

Due to rising development costs, this is the final release to use World United as a source.

## World and routes

- **Both configurations** let you drive to Tri-City Bay and San Juan. The old suspension bridge and the Rockport Turnpike on the Rockport side have been replaced by Rainbow Bridge and the loop bridge. Road closure equipment at the junctions, collision, and distant levels of detail (LOD) have also been updated.
- **With World United**, the additional stadium and two routes between Rockport and Palmont are open. Without World United, the affected road closures from the original W2C remain in place, with the exception of the San Juan entrance on the Palmont University side. The temporary road-opening add-on has also been discontinued due to development costs.

## Maps and facilities

- Rainbow Bridge and Tri-City Bay now appear on both the world map and the radar map. With World United enabled, both maps also show the newly opened roads, San Juan, and the stadium.
- Added markers, entrance rings, and entry triggers for Tri-City Bay safehouses, shops, and dealerships. Radar facility markers update when you leave the city where you spawned at startup, including when traveling to Tri-City Bay or Palmont.
- Tri-City Bay hiding spots appear during pursuit cooldown. The radar has 32 slots for each facility type.

## Textures, lighting, sky, and water

- Reduced overexposure from tunnel ceiling lights and construction lights, and corrected the glow of streetlight fixtures and building windows. With SunSet, streetlights, building lights, and distant nighttime city lights are on during early morning, early evening, and at night. Some areas still need tuning.
- Corrected sun rendering in W2CMWAtmosphere and included the sea-surface mask settings from Sandbox United. W2CMWAtmosphere requires SunSet and TexWizard. You can enable it during conversion or export it as an optional add-on.

## Updating from RC6.1

Fixed a rollback utility startup error that occurred when it could not load the `bundle` module.

1. Close the game and back up your saves and settings. To remove an existing RC6.1 installation, run `W2CMWPublic/W2CMW-Rollback.exe` from that installation to restore the original Most Wanted files managed by the converter.
2. Extract the β 0.1.0 ZIP to a new location and launch `W2C-to-MW-Converter.exe`. Select your original W2C 2.0.0 files and the target game directory. If the target has already been modified by Redux or another mod, also provide an unmodified Most Wanted installation as a reference.
3. Choose the configuration and quality level, then convert to a new output directory outside the game folder. If you enable World United, provide compatible originals. Install the generated pack once the converter has finished verifying it.

## Known issues

1. Some distant scenery can display incorrectly with World United enabled. Most of these issues have been resolved, but a few remain.
2. Tri-City Bay conversion is still incomplete. Some movable props and all pursuit breakers for that area are missing.
3. Performance can still drop, likely due to 32-bit process limits. This is a demanding map mod. It requires GPU performance, fast single-core CPU performance, memory bandwidth, and storage read speeds.
4. W2CMWAtmosphere is a prototype. It makes previously inconsistent sky rendering more consistent, though some skies can still look unnatural.

The distribution ZIP includes converted Carbon textures and pursuit assets and converted Tri-City Bay assets from Undercover as separate packs. W2C 2.0.0 and World United are generated locally from the user's originals. The β 0.1.0 source on GitHub contains no converted assets.

β 0.1.0 uses the current converter runtime. The **ZL World Loader** is being considered as its successor.

This free fan-made mod is unaffiliated with Electronic Arts. Carbon and Undercover are credited to Electronic Arts, W2C to MaxHwoy and contributors, and World United to the WorldUnited.gg team. [W2C download](https://nfsmods.xyz/mod/3041) [WorldUnited.gg](https://worldunited.gg/)
