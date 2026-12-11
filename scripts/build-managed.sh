#!/usr/bin/env bash
# Builds the port's own managed assemblies into dist/managed/.
#
# Right now that is just the Steamworks.NET stub, which is not optional:
# Celeste's Main returns early unless SteamAPI.Init() reports success, and the
# real Steamworks.NET would throw DllNotFoundException on a console instead of
# returning false. See src/steamstub/Steamworks.NET.cs for the full rationale.
set -euo pipefail
cd "$(dirname "$0")/.."

OUT=dist/managed
mkdir -p "$OUT"

CSC=""
for candidate in mcs csc; do
  if command -v "$candidate" >/dev/null 2>&1; then CSC="$candidate"; break; fi
done
if [ -z "$CSC" ]; then
  echo "error: no C# compiler found (install Mono for mcs, or the .NET SDK for csc)" >&2
  exit 1
fi

"$CSC" -target:library -nologo \
  -out:"$OUT/Steamworks.NET.dll" \
  src/steamstub/Steamworks.NET.cs

# The content hook: reads the port's .cvtx container and replaces
# Monocle.VirtualTexture::Reload, so atlases can be block-compressed rather than
# expanded to RGBA. Required on hardware -- the RGBA form is 1010 MiB against
# roughly 340 MiB of usable RAM. Reflection only, so it builds without Celeste.exe
# or FNA.dll, neither of which the port may reference.
"$CSC" -target:library -nologo \
  -out:"$OUT/CelesteVitaContent.dll" \
  src/contenthook/CvtxImage.cs \
  src/contenthook/DataImage.cs \
  src/contenthook/CvtxPak.cs \
  src/contenthook/FastRle.cs \
  src/contenthook/SpriteFastPath.cs \
  src/contenthook/TileGridFast.cs \
  src/contenthook/TileReplay.cs \
  src/contenthook/TileStampScan.cs \
  src/contenthook/ParticleFast.cs \
  src/contenthook/FlagFast.cs \
  src/contenthook/RuntimeIL.cs \
  src/contenthook/CollisionFast.cs \
  src/contenthook/CameraEdges.cs \
  src/contenthook/RuntimeShape.cs \
  src/contenthook/CrystalFillers.cs \
  src/contenthook/CrystalBorders.cs \
  src/contenthook/StaticClouds.cs \
  src/contenthook/DebugCrystalExpand.cs \
  src/contenthook/DebugCrystalCycle.cs \
  src/contenthook/PathfinderGrid.cs \
  src/contenthook/PathfinderNative.cs \
  src/contenthook/LightningEdges.cs \
  src/contenthook/SineEase.cs \
  src/contenthook/BlackholeColors.cs \
  src/contenthook/BlackholeMesh.cs \
  src/contenthook/SceneIntervals.cs \
  src/contenthook/DebrisPause.cs \
  src/contenthook/PlatformRounding.cs \
  src/contenthook/RiderList.cs \
  src/contenthook/UpdateLists.cs \
  src/contenthook/ClutterWave.cs \
  src/contenthook/ClutterCull.cs \
  src/contenthook/TargetNames.cs \
  src/contenthook/BarrierParticles.cs \
  src/contenthook/TentacleMath.cs \
  src/contenthook/TentacleMesh.cs \
  src/contenthook/BossStarfieldMath.cs \
  src/contenthook/WaterMesh.cs \
  src/contenthook/CrystalDebrisBudget.cs \
  src/contenthook/StarfieldPause.cs \
  src/contenthook/DecorativeBudget.cs \
  src/contenthook/DebugScene.cs \
  src/contenthook/DebugDialogue.cs \
  src/contenthook/DialogueVoiceWait.cs \
  src/contenthook/DebugSeekerTrace.cs \
  src/contenthook/VirtualTextureLoader.cs \
  src/contenthook/StateProbe.cs \
  src/contenthook/DeathTest.cs \
  src/contenthook/PortraitProbe.cs \
  src/contenthook/GraphicsMenu.cs \
  src/contenthook/ButtonAssign.cs \
  src/contenthook/ConsoleText.cs \
  src/contenthook/TouchMenu.cs \
  src/contenthook/ExitSave.cs \
  src/contenthook/VitaLifecycle.cs \
  src/contenthook/VitaControls.cs \
  src/contenthook/Microbench.cs \
  src/contenthook/TrackerTypes.cs \
  src/contenthook/IgnoreCaseLookups.cs \
  src/contenthook/CompiledHooks.cs \
  src/contenthook/CompiledRenderHooks.cs \
  src/contenthook/CollisionLists.cs \
  src/contenthook/CvtxAlpha.cs
echo "built $OUT/CelesteVitaContent.dll"

echo "built $OUT/Steamworks.NET.dll"

# The reference has to stay at 10.0.0.0 or Celeste.exe will not bind to it.
if command -v monodis >/dev/null 2>&1; then
  version=$(monodis --assembly "$OUT/Steamworks.NET.dll" | awk '/^Version:/ {print $2}')
  if [ "$version" != "10.0.0.0" ]; then
    echo "error: Steamworks.NET stub is version $version, Celeste requires 10.0.0.0" >&2
    exit 1
  fi
  echo "verified assembly version $version"
fi
