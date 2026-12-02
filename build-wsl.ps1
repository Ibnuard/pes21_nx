param(
  [string]$Distro = "Ubuntu",
  [int]$Jobs = 0,
  [ValidateRange(0,64)][int]$LtoJobs = 0,
  [string]$OutputDirectory = "",
  [long]$ExpectedPatchObbSize = 0,
  [string]$LooseManifest = "",
  [string]$BadgeAtlas = "",
  [string]$MigrationTeamInclude = "",
  [string]$MigrationRosterInclude = "",
  [string]$LeagueScorerInclude = "",
  [string]$CupCatalogHeader = "",
  [string]$LeagueCatalogHeader = "",
  [string]$MasterLeagueCatalog = "",
  [string]$PlayerCommentaryCatalog = "",
  [string]$PlayerCommentaryPolicyCatalog = "",
  [switch]$DisablePesdbAuthoritativeOvr,
  [switch]$PlayerMigrationCanary,
  [switch]$LooseCpkFull,
  [switch]$Diagnostics,
  [switch]$PerfTrace,
  [switch]$NearCameraTrace,
  [switch]$StartupRenderAudit,
  [switch]$MiniSoccerExperiment
)

$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path -LiteralPath $PSScriptRoot).Path
# Fail before compiling if the shared FNX launcher artwork is missing/invalid.
$iconChecker = Join-Path $projectRoot "scripts\check-nro-icon.ps1"
$buildIcon = Join-Path $projectRoot "icon.jpg"
& $iconChecker -IconPath $buildIcon
$oldProjectRoot = $env:PES21_NX_PROJECT_ROOT
$oldWslEnv = $env:WSLENV
$oldDiagnostics = $env:PES21_NX_DIAGNOSTICS
$oldPerfTrace = $env:PES21_NX_PERF_TRACE
$oldNearCameraTrace = $env:PES21_NX_NEAR_CAMERA_TRACE
$oldStartupRenderAudit = $env:PES21_NX_STARTUP_RENDER_AUDIT
$oldMiniSoccerExperiment = $env:PES21_NX_MINI_SOCCER_EXPERIMENT
$oldJobs = $env:PES21_NX_BUILD_JOBS
$oldLtoJobs = $env:PES21_NX_LTO_JOBS
$oldOutputRoot = $env:PES21_NX_BUILD_OUTPUT_ROOT
$oldPesdbAuthoritativeOvr = $env:PES21_NX_PESDB_AUTHORITATIVE_OVR
$oldPlayerMigrationCanary = $env:PES21_NX_PLAYER_MIGRATION_CANARY
$oldLooseCpkFull = $env:PES21_NX_LOOSE_CPK_FULL
$oldExpectedPatchObbSize = $env:PES21_NX_EXPECTED_PATCH_OBB_SIZE
$oldBadgeAtlas = $env:PES21_NX_BADGE_ATLAS
$oldMigrationTeamInclude = $env:PES21_NX_MIGRATION_TEAM_INCLUDE
$oldMigrationRosterInclude = $env:PES21_NX_MIGRATION_ROSTER_INCLUDE
$oldLeagueScorerInclude = $env:PES21_NX_LEAGUE_SCORER_INCLUDE
$oldCupCatalogHeader = $env:PES21_NX_CUP_CATALOG_HEADER
$oldLeagueCatalogHeader = $env:PES21_NX_LEAGUE_CATALOG_HEADER
$oldMasterLeagueCatalog = $env:PES21_NX_MASTER_LEAGUE_CATALOG
$oldPlayerCommentaryCatalog = $env:PES21_NX_PLAYER_COMMENTARY_CATALOG
$oldPlayerCommentaryPolicyCatalog = $env:PES21_NX_PLAYER_COMMENTARY_POLICY_CATALOG

function Resolve-ProjectInput([string]$Value) {
  $candidate = if ([IO.Path]::IsPathRooted($Value)) {
    $Value
  } else {
    Join-Path $projectRoot $Value
  }
  return (Resolve-Path -LiteralPath $candidate).Path
}

try {
  if ($StartupRenderAudit -and ($Diagnostics -or $PerfTrace -or $NearCameraTrace)) {
    throw "StartupRenderAudit must be used alone; it does not enable draw/GPU diagnostics."
  }
  $buildOutputRoot = if ($OutputDirectory) {
    [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
  } else {
    $projectRoot
  }
  $manifestPath = if ($LooseManifest) {
    Resolve-ProjectInput $LooseManifest
  } else {
    $candidate = Join-Path $buildOutputRoot "LooseCpk/manifest.txt"
    if (Test-Path -LiteralPath $candidate -PathType Leaf) { $candidate } else { "" }
  }
  if ($manifestPath) {
    $manifestHeader = Get-Content -LiteralPath $manifestPath -TotalCount 1
    if ($manifestHeader -notmatch '^PESNX_LOOSE_CPK_V2 ([0-9a-f]{16}) ([0-9]+) [0-9a-f]{64}$') {
      throw "Full-loose manifest header is invalid: $manifestPath"
    }
    $manifestBuildId = $Matches[1]
    $manifestObbSize = [long]$Matches[2]
    if (-not $PlayerMigrationCanary -or -not $LooseCpkFull -or
        $ExpectedPatchObbSize -ne $manifestObbSize) {
      throw "Full-loose build requires -PlayerMigrationCanary -LooseCpkFull -ExpectedPatchObbSize $manifestObbSize"
    }
    if (-not $MigrationRosterInclude -or -not $MigrationTeamInclude -or -not $BadgeAtlas) {
      throw "Full-loose build requires the paired roster include, team include, and badge atlas"
    }
    $rosterPath = Resolve-ProjectInput $MigrationRosterInclude
    $rosterHeader = Get-Content -LiteralPath $rosterPath -TotalCount 8 | Out-String
    if (-not $rosterHeader.Contains("#define PES21_PLAYER_MIGRATION_BUILD_ID `"$manifestBuildId`"")) {
      throw "Migration roster build ID differs from LooseCpk manifest: $manifestBuildId"
    }
    $teamPath = Resolve-ProjectInput $MigrationTeamInclude
    $teamHeader = Get-Content -LiteralPath $teamPath -TotalCount 4 | Out-String
    if (-not ($teamHeader.Contains("Catalog content ID: $manifestBuildId") -or
              $teamHeader.Contains("Paired loose CPK build ID: $manifestBuildId"))) {
      throw "Migration selector is not paired with LooseCpk manifest: $manifestBuildId"
    }
    if ($PlayerCommentaryPolicyCatalog) {
      $commentaryPolicy = Get-Content -LiteralPath (Resolve-ProjectInput $PlayerCommentaryPolicyCatalog) -Raw
      if (-not $commentaryPolicy.Contains("#define PLAYER_COMMENTARY_RUNTIME_PAIR `"$manifestBuildId`"")) {
        throw "Player commentary policy is not paired with LooseCpk manifest: $manifestBuildId"
      }
    }
    $candidateObb = Join-Path (Split-Path -Parent (Split-Path -Parent $manifestPath)) "patch.305030001.jp.nyan2021.pesam.obb"
    if ((Test-Path -LiteralPath $candidateObb -PathType Leaf) -and
        (Get-Item -LiteralPath $candidateObb).Length -ne $manifestObbSize) {
      throw "Candidate dummy OBB size differs from LooseCpk manifest"
    }
    Write-Host "Full-loose pair preflight: manifest/selector/roster ID $manifestBuildId; dummy OBB $manifestObbSize bytes"
  }
  New-Item -ItemType Directory -Path $buildOutputRoot -Force | Out-Null
  if ($MasterLeagueCatalog) {
    $careerHeader = Get-Content -LiteralPath (Resolve-ProjectInput $MasterLeagueCatalog) -TotalCount 4 | Out-String
    if (-not $manifestPath -or -not $careerHeader.Contains("#define ML_CATALOG_PAIR_ID `"$manifestBuildId`"")) {
      throw "Master League catalog requires its exact paired full-loose manifest"
    }
  }
  $env:PES21_NX_PROJECT_ROOT = $projectRoot
  $env:PES21_NX_DIAGNOSTICS = if ($Diagnostics) { "1" } else { "0" }
  $env:PES21_NX_PERF_TRACE = if ($PerfTrace) { "1" } else { "0" }
  $env:PES21_NX_NEAR_CAMERA_TRACE = if ($NearCameraTrace) { "1" } else { "0" }
  $env:PES21_NX_STARTUP_RENDER_AUDIT = if ($StartupRenderAudit) { "1" } else { "0" }
  $env:PES21_NX_MINI_SOCCER_EXPERIMENT = if ($MiniSoccerExperiment) { "1" } else { "0" }
  $env:PES21_NX_BUILD_JOBS = if ($Jobs -gt 0) { "$Jobs" } else { "" }
  $env:PES21_NX_LTO_JOBS = if ($LtoJobs -gt 0) { "$LtoJobs" } else { "auto" }
  $env:PES21_NX_BUILD_OUTPUT_ROOT = $buildOutputRoot
  $env:PES21_NX_PESDB_AUTHORITATIVE_OVR = if ($DisablePesdbAuthoritativeOvr) { "0" } else { "1" }
  $env:PES21_NX_PLAYER_MIGRATION_CANARY = if ($PlayerMigrationCanary) { "1" } else { "0" }
  $env:PES21_NX_LOOSE_CPK_FULL = if ($LooseCpkFull) { "1" } else { "0" }
  $env:PES21_NX_EXPECTED_PATCH_OBB_SIZE = "$ExpectedPatchObbSize"
  $env:PES21_NX_BADGE_ATLAS = if ($BadgeAtlas) {
    Resolve-ProjectInput $BadgeAtlas
  } else { "" }
  $env:PES21_NX_MIGRATION_TEAM_INCLUDE = if ($MigrationTeamInclude) {
    Resolve-ProjectInput $MigrationTeamInclude
  } else { "" }
  $env:PES21_NX_MIGRATION_ROSTER_INCLUDE = if ($MigrationRosterInclude) {
    Resolve-ProjectInput $MigrationRosterInclude
  } else { "" }
  $env:PES21_NX_LEAGUE_SCORER_INCLUDE = if ($LeagueScorerInclude) {
    Resolve-ProjectInput $LeagueScorerInclude
  } else { "" }
  $env:PES21_NX_CUP_CATALOG_HEADER = if ($CupCatalogHeader) {
    Resolve-ProjectInput $CupCatalogHeader
  } else { "" }
  $env:PES21_NX_LEAGUE_CATALOG_HEADER = if ($LeagueCatalogHeader) {
    Resolve-ProjectInput $LeagueCatalogHeader
  } else { "" }
  $env:WSLENV = if ($oldWslEnv) {
    "$oldWslEnv`:PES21_NX_PROJECT_ROOT/p`:PES21_NX_DIAGNOSTICS`:PES21_NX_PERF_TRACE`:PES21_NX_BUILD_JOBS`:PES21_NX_BUILD_OUTPUT_ROOT/p`:PES21_NX_PESDB_AUTHORITATIVE_OVR`:PES21_NX_PLAYER_MIGRATION_CANARY`:PES21_NX_LOOSE_CPK_FULL`:PES21_NX_EXPECTED_PATCH_OBB_SIZE`:PES21_NX_BADGE_ATLAS/p`:PES21_NX_MIGRATION_TEAM_INCLUDE/p`:PES21_NX_MIGRATION_ROSTER_INCLUDE/p`:PES21_NX_LEAGUE_SCORER_INCLUDE/p`:PES21_NX_CUP_CATALOG_HEADER/p`:PES21_NX_LEAGUE_CATALOG_HEADER/p"
  } else {
    "PES21_NX_PROJECT_ROOT/p`:PES21_NX_DIAGNOSTICS`:PES21_NX_PERF_TRACE`:PES21_NX_BUILD_JOBS`:PES21_NX_BUILD_OUTPUT_ROOT/p`:PES21_NX_PESDB_AUTHORITATIVE_OVR`:PES21_NX_PLAYER_MIGRATION_CANARY`:PES21_NX_LOOSE_CPK_FULL`:PES21_NX_EXPECTED_PATCH_OBB_SIZE`:PES21_NX_BADGE_ATLAS/p`:PES21_NX_MIGRATION_TEAM_INCLUDE/p`:PES21_NX_MIGRATION_ROSTER_INCLUDE/p`:PES21_NX_LEAGUE_SCORER_INCLUDE/p`:PES21_NX_CUP_CATALOG_HEADER/p`:PES21_NX_LEAGUE_CATALOG_HEADER/p"
  }

  $env:PES21_NX_MASTER_LEAGUE_CATALOG = if ($MasterLeagueCatalog) { Resolve-ProjectInput $MasterLeagueCatalog } else { "" }
  $env:PES21_NX_PLAYER_COMMENTARY_CATALOG = if ($PlayerCommentaryCatalog) { Resolve-ProjectInput $PlayerCommentaryCatalog } else { "" }
  $env:PES21_NX_PLAYER_COMMENTARY_POLICY_CATALOG = if ($PlayerCommentaryPolicyCatalog) {
    Resolve-ProjectInput $PlayerCommentaryPolicyCatalog
  } else { "" }
  $env:WSLENV += ":PES21_NX_PLAYER_COMMENTARY_CATALOG/p"
  $env:WSLENV += ":PES21_NX_PLAYER_COMMENTARY_POLICY_CATALOG/p"
  $env:WSLENV += ":PES21_NX_MASTER_LEAGUE_CATALOG/p"
  $env:WSLENV += ":PES21_NX_NEAR_CAMERA_TRACE"
  $env:WSLENV += ":PES21_NX_STARTUP_RENDER_AUDIT"
  $env:WSLENV += ":PES21_NX_MINI_SOCCER_EXPERIMENT"
  $env:WSLENV += ":PES21_NX_LTO_JOBS"

  $buildScript = @'
set -euo pipefail

# Keep the active checkout outside /tmp: its WSL lifecycle can replace that
# directory while a slow source copy is running. This private cache uses the
# distro's own volume (D: on the development host).
build_cache_root="$HOME/.cache/pes21-nx-builds"
mkdir -p "$build_cache_root"
build_dir=$(mktemp -d "$build_cache_root/build.XXXXXX")
trap 'rm -rf "$build_dir"' EXIT

tar -C "$PES21_NX_PROJECT_ROOT" \
  --exclude=.git --exclude=dist --exclude=build \
  --exclude=tools --exclude=tests --exclude=scripts --exclude='*.md' \
  --exclude='data/*.json' --exclude=data/exhibition_badges \
  --exclude=local-inputs --exclude=local-debug --exclude=local-checkpoints \
  --exclude=guides/decompiler/raw \
  --exclude=.codex-dex --exclude=.codex-jadx --exclude=.codex-pak \
  --exclude='.tmp*' \
  --exclude=clean-package-removed --exclude=logs --exclude='$out' \
  --exclude=prepared_assets --exclude=EFOOTBALL10_extracted \
  --exclude=offline-responses --exclude=runtime-unused-cpk \
  --exclude=assets --exclude=Download --exclude=PesMobile \
  --exclude=SaveData --exclude=UE4Game \
  --exclude='*.so' --exclude='*.obb' --exclude='*.pak' \
  --exclude='*.cpk' --exclude='*.cfg' --exclude='debug*.log' \
  --exclude='*.xapk' \
  --exclude=pes21_nx.nro --exclude=pes21_nx.elf --exclude=pes21_nx.nacp \
  -cf - . | tar -C "$build_dir" -xf -
cd "$build_dir"

if [[ -n "${PES21_NX_BADGE_ATLAS:-}" ]]; then
  cp "$PES21_NX_BADGE_ATLAS" data/badge_atlas.bin
  badge_header=$(dirname "$PES21_NX_BADGE_ATLAS")/badge_atlas.h
  if [[ -f "$badge_header" ]]; then
    cp "$badge_header" source/badge_atlas.h
  fi
fi
if [[ -n "${PES21_NX_MIGRATION_TEAM_INCLUDE:-}" ]]; then
  cp "$PES21_NX_MIGRATION_TEAM_INCLUDE" source/exhibition_teams_migration_generated.inc
fi
if [[ -n "${PES21_NX_MIGRATION_ROSTER_INCLUDE:-}" ]]; then
  cp "$PES21_NX_MIGRATION_ROSTER_INCLUDE" source/exhibition_rosters_migration_canary_generated.inc
fi
if [[ -n "${PES21_NX_LEAGUE_SCORER_INCLUDE:-}" ]]; then
  cp "$PES21_NX_LEAGUE_SCORER_INCLUDE" source/league_scorer_pool_generated.inc
fi
if [[ -n "${PES21_NX_CUP_CATALOG_HEADER:-}" ]]; then
  cp "$PES21_NX_CUP_CATALOG_HEADER" source/fl26_cup_catalog_generated.h
fi
if [[ -n "${PES21_NX_LEAGUE_CATALOG_HEADER:-}" ]]; then
  cp "$PES21_NX_LEAGUE_CATALOG_HEADER" source/fl26_league_catalog_generated.h
fi
if [[ -n "${PES21_NX_MASTER_LEAGUE_CATALOG:-}" ]]; then
  cp "$PES21_NX_MASTER_LEAGUE_CATALOG" source/master_league_catalog_generated.inc
fi
if [[ -n "${PES21_NX_PLAYER_COMMENTARY_CATALOG:-}" ]]; then
  cp "$PES21_NX_PLAYER_COMMENTARY_CATALOG" source/player_commentary_roster_catalog.h
fi
if [[ -n "${PES21_NX_PLAYER_COMMENTARY_POLICY_CATALOG:-}" ]]; then
  cp "$PES21_NX_PLAYER_COMMENTARY_POLICY_CATALOG" source/player_commentary_catalog.h
fi

export DEVKITPRO=/opt/devkitpro
export DEVKITA64=/opt/devkitpro/devkitA64
export PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:/usr/bin:/bin

make clean
jobs="${PES21_NX_BUILD_JOBS:-$(nproc)}"
lto_jobs="${PES21_NX_LTO_JOBS:-auto}"
link_build_id=$(
  {
    find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum
    printf '%s\n' \
      "DIAGNOSTICS=${PES21_NX_DIAGNOSTICS:-0}" \
      "PERF_TRACE=${PES21_NX_PERF_TRACE:-0}" \
      "NEAR_CAMERA_TRACE=${PES21_NX_NEAR_CAMERA_TRACE:-0}" \
      "STARTUP_RENDER_AUDIT=${PES21_NX_STARTUP_RENDER_AUDIT:-0}" \
      "PES_MINI_SOCCER_EXPERIMENT=${PES21_NX_MINI_SOCCER_EXPERIMENT:-0}" \
      "LTO_JOBS=$lto_jobs" \
      "PES_PESDB_AUTHORITATIVE_OVR=${PES21_NX_PESDB_AUTHORITATIVE_OVR:-1}" \
      "PES_PLAYER_MIGRATION_CANARY=${PES21_NX_PLAYER_MIGRATION_CANARY:-0}" \
      "PES_LOOSE_CPK_FULL=${PES21_NX_LOOSE_CPK_FULL:-0}" \
      "PES_EXPECTED_PATCH_OBB_SIZE=${PES21_NX_EXPECTED_PATCH_OBB_SIZE:-0}"
  } | sha256sum | cut -c1-40
)
make -j"$jobs" \
  LTOFLAGS="-flto=$lto_jobs -fuse-linker-plugin" \
  DIAGNOSTICS="${PES21_NX_DIAGNOSTICS:-0}" \
  PERF_TRACE="${PES21_NX_PERF_TRACE:-0}" \
  NEAR_CAMERA_TRACE="${PES21_NX_NEAR_CAMERA_TRACE:-0}" \
  STARTUP_RENDER_AUDIT="${PES21_NX_STARTUP_RENDER_AUDIT:-0}" \
  PES_MINI_SOCCER_EXPERIMENT="${PES21_NX_MINI_SOCCER_EXPERIMENT:-0}" \
  PES_PESDB_AUTHORITATIVE_OVR="${PES21_NX_PESDB_AUTHORITATIVE_OVR:-1}" \
  PES_PLAYER_MIGRATION_CANARY="${PES21_NX_PLAYER_MIGRATION_CANARY:-0}" \
  PES_LOOSE_CPK_FULL="${PES21_NX_LOOSE_CPK_FULL:-0}" \
  PES_EXPECTED_PATCH_OBB_SIZE="${PES21_NX_EXPECTED_PATCH_OBB_SIZE:-0}" \
  ICON=icon.jpg \
  LINK_BUILD_ID="$link_build_id"

cp pes21_nx.nro "$PES21_NX_BUILD_OUTPUT_ROOT/"
cp pes21_nx.elf "$PES21_NX_BUILD_OUTPUT_ROOT/"
cp pes21_nx.nacp "$PES21_NX_BUILD_OUTPUT_ROOT/"
'@

  $temporaryScript = Join-Path ([IO.Path]::GetTempPath()) "pes21_nx_build_$PID.sh"
  try {
    [IO.File]::WriteAllText(
      $temporaryScript,
      $buildScript,
      (New-Object Text.UTF8Encoding($false))
    )
    $drive = $temporaryScript.Substring(0, 1).ToLowerInvariant()
    $pathPart = $temporaryScript.Substring(2).Replace("\", "/")
    $linuxScript = "/mnt/$drive$pathPart"
    & wsl.exe -d $Distro -- bash $linuxScript
    if ($LASTEXITCODE -ne 0) {
      throw "WSL build failed with exit code $LASTEXITCODE."
    }
  } finally {
    Remove-Item -LiteralPath $temporaryScript -Force -ErrorAction SilentlyContinue
  }

  $builtNro = Join-Path $buildOutputRoot "pes21_nx.nro"
  # Verify the embedded artwork before promoting any output to dist.
  & $iconChecker -IconPath $buildIcon -NroPath $builtNro
  $runtimeNro = Join-Path $projectRoot "dist\pes21_nx\pes21_nx.nro"
  if (-not $OutputDirectory -and
      (Test-Path -LiteralPath (Split-Path -Parent $runtimeNro))) {
    Copy-Item -LiteralPath $builtNro -Destination $runtimeNro -Force
  }

  Get-Item -LiteralPath $builtNro |
    Select-Object FullName, Length, LastWriteTime
  if (Test-Path -LiteralPath $runtimeNro) {
    Get-Item -LiteralPath $runtimeNro |
      Select-Object FullName, Length, LastWriteTime
  }
} finally {
  $env:PES21_NX_LTO_JOBS = $oldLtoJobs
  $env:PES21_NX_PLAYER_COMMENTARY_CATALOG = $oldPlayerCommentaryCatalog
  $env:PES21_NX_PLAYER_COMMENTARY_POLICY_CATALOG = $oldPlayerCommentaryPolicyCatalog
  $env:PES21_NX_STARTUP_RENDER_AUDIT = $oldStartupRenderAudit
  $env:PES21_NX_MINI_SOCCER_EXPERIMENT = $oldMiniSoccerExperiment
  $env:PES21_NX_NEAR_CAMERA_TRACE = $oldNearCameraTrace
  $env:PES21_NX_MASTER_LEAGUE_CATALOG = $oldMasterLeagueCatalog
  if ($null -eq $oldProjectRoot) {
    Remove-Item Env:PES21_NX_PROJECT_ROOT -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_PROJECT_ROOT = $oldProjectRoot
  }
  if ($null -eq $oldWslEnv) {
    Remove-Item Env:WSLENV -ErrorAction SilentlyContinue
  } else {
    $env:WSLENV = $oldWslEnv
  }
  if ($null -eq $oldDiagnostics) {
    Remove-Item Env:PES21_NX_DIAGNOSTICS -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_DIAGNOSTICS = $oldDiagnostics
  }
  if ($null -eq $oldPerfTrace) {
    Remove-Item Env:PES21_NX_PERF_TRACE -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_PERF_TRACE = $oldPerfTrace
  }
  if ($null -eq $oldJobs) {
    Remove-Item Env:PES21_NX_BUILD_JOBS -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_BUILD_JOBS = $oldJobs
  }
  if ($null -eq $oldOutputRoot) {
    Remove-Item Env:PES21_NX_BUILD_OUTPUT_ROOT -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_BUILD_OUTPUT_ROOT = $oldOutputRoot
  }
  if ($null -eq $oldPesdbAuthoritativeOvr) {
    Remove-Item Env:PES21_NX_PESDB_AUTHORITATIVE_OVR -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_PESDB_AUTHORITATIVE_OVR = $oldPesdbAuthoritativeOvr
  }
  if ($null -eq $oldPlayerMigrationCanary) {
    Remove-Item Env:PES21_NX_PLAYER_MIGRATION_CANARY -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_PLAYER_MIGRATION_CANARY = $oldPlayerMigrationCanary
  }
  if ($null -eq $oldLooseCpkFull) {
    Remove-Item Env:PES21_NX_LOOSE_CPK_FULL -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_LOOSE_CPK_FULL = $oldLooseCpkFull
  }
  if ($null -eq $oldExpectedPatchObbSize) {
    Remove-Item Env:PES21_NX_EXPECTED_PATCH_OBB_SIZE -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_EXPECTED_PATCH_OBB_SIZE = $oldExpectedPatchObbSize
  }
  if ($null -eq $oldBadgeAtlas) {
    Remove-Item Env:PES21_NX_BADGE_ATLAS -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_BADGE_ATLAS = $oldBadgeAtlas
  }
  if ($null -eq $oldMigrationTeamInclude) {
    Remove-Item Env:PES21_NX_MIGRATION_TEAM_INCLUDE -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_MIGRATION_TEAM_INCLUDE = $oldMigrationTeamInclude
  }
  if ($null -eq $oldMigrationRosterInclude) {
    Remove-Item Env:PES21_NX_MIGRATION_ROSTER_INCLUDE -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_MIGRATION_ROSTER_INCLUDE = $oldMigrationRosterInclude
  }
  if ($null -eq $oldLeagueScorerInclude) {
    Remove-Item Env:PES21_NX_LEAGUE_SCORER_INCLUDE -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_LEAGUE_SCORER_INCLUDE = $oldLeagueScorerInclude
  }
  if ($null -eq $oldCupCatalogHeader) {
    Remove-Item Env:PES21_NX_CUP_CATALOG_HEADER -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_CUP_CATALOG_HEADER = $oldCupCatalogHeader
  }
  if ($null -eq $oldLeagueCatalogHeader) {
    Remove-Item Env:PES21_NX_LEAGUE_CATALOG_HEADER -ErrorAction SilentlyContinue
  } else {
    $env:PES21_NX_LEAGUE_CATALOG_HEADER = $oldLeagueCatalogHeader
  }
}
