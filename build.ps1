<#
.SYNOPSIS
  Builds the hosts of the HPL museum with one command on Visual Studio 2022+: HPL2 (Amnesia: The Dark Descent,
  Amnesia: A Machine for Pigs) and HPL1 (Penumbra: Overture).

.DESCRIPTION
  1. Checks git, Visual Studio 2022 or newer with C++ (Win32) and the CMake that comes with it.
  2. Sources are git submodules (commits pinned in this repository):
       museum\hpl2-tdd   - FrictionalGames/AmnesiaTheDarkDescent (HPL2 + dependencies.zip)
       museum\hpl2-amfp  - FrictionalGames/AmnesiaAMachineForPigs (HPL2, later revision + dependencies.zip)
       museum\hpl1       - FrictionalGames/HPL1Engine
       museum\penumbra   - FrictionalGames/PenumbraOverture (the game: how it sets the engine up, Init.cpp)
       museum\libs\*     - what HPL1 was released without: AngelScript 2.7.1b, Newton 1.53 SDK, SDL_image 1.2
     Each run: submodule update + reset of our changes (reset --hard, clean).
  3. Applies the build fixes (hosts\<engine>\patches\<exhibit>) - only what modern compilers reject; the renderers
     are never changed.
  4. Unpacks the tree's dependencies.zip (HPL2), builds the engine as a static library and hplBridge.exe with CMake
     (hosts\hpl2\CMakeLists.txt, hosts\hpl1\CMakeLists.txt), Win32. For HPL1 it first assembles deps\hpl1:
     headers from the submodules and dependencies.zip, import libraries made from the DLLs of the installed
     Penumbra (dumpbin /exports -> lib /def), so the host links against exactly the libraries the game runs with.
  5. Lays out runtime\<exhibit>: bin\hplBridge.exe + the DLLs of the installed game, game_path.txt, hpb_scene\.
     The host runs in the game folder: shaders, textures and maps are the game's own; the game is not changed.

.EXAMPLE
  build.bat -TddGame "C:\Games\Amnesia The Dark Descent"
  build.bat -Exhibit hpl2-amfp -AmfpGame "C:\Games\Amnesia A Machine For Pigs"
  build.bat -Exhibit hpl1 -PenumbraGame "C:\Games\Penumbra Overture"
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'RelWithDebInfo', 'Debug')] [string] $Config = 'Release',
    [switch] $NoFetch,
    [switch] $Rebuild,
    # installed games (folder with resources.cfg); remembered in runtime\<exhibit>\game_path.txt
    [string] $TddGame = '',
    [string] $AmfpGame = '',
    [string] $PenumbraGame = '',
    [ValidateSet('all', 'hpl2-tdd', 'hpl2-amfp', 'hpl1')] [string[]] $Exhibit = @('all')
)

$ErrorActionPreference = 'Stop'
$Root    = Split-Path -Parent $MyInvocation.MyCommand.Path
$Museum  = Join-Path $Root 'museum'
$Build   = Join-Path $Root 'build'
$Runtime = Join-Path $Root 'runtime'
$all = $Exhibit -contains 'all'
$want = @{
    'hpl2-tdd'  = $all -or ($Exhibit -contains 'hpl2-tdd')
    'hpl2-amfp' = $all -or ($Exhibit -contains 'hpl2-amfp')
    # HPL1 needs the installed Penumbra already for the build (import libraries from its DLLs)
    'hpl1'      = ($Exhibit -contains 'hpl1') -or ($all -and ($PenumbraGame -or (Test-Path (Join-Path $Runtime 'hpl1\game_path.txt'))))
}

function Step($text) { Write-Host ''; Write-Host "== $text" -ForegroundColor Cyan }
function Ok($text)   { Write-Host "   $text" -ForegroundColor Green }
function Info($text) { Write-Host "   $text" }
function Warn($text) { Write-Host "   $text" -ForegroundColor Yellow }
function Fail($text) { Write-Host ''; Write-Host "ERROR: $text" -ForegroundColor Red; exit 1 }

function Run($exe, [string[]] $argv) {
    # PowerShell 5.1: stderr of tools under Stop becomes an exception - only the exit code matters here
    $ErrorActionPreference = 'Continue'
    & $exe @argv 2>&1 | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { $_ } } | Out-Host
    return $LASTEXITCODE
}

function Reset-Submodule($dir) {
    if ((Run 'git' @('-C', $dir, 'reset', '-q', '--hard')) -ne 0) { Fail "git reset in $dir" }
    Run 'git' @('-C', $dir, 'clean', '-q', '-f', '-d') | Out-Null
    Ok "$(Split-Path $dir -Leaf): $(git -C $dir log -1 --format='%h %ad %s' --date=short)"
}

function Game-Path($exhibit, $given) {
    # the game folder: given now (remembered) or from runtime\<exhibit>\game_path.txt
    $rt = Join-Path $Runtime $exhibit
    $file = Join-Path $rt 'game_path.txt'
    New-Item -ItemType Directory -Force $rt | Out-Null
    if ($given) {
        $given = (Resolve-Path $given).Path
        # Steam keeps the Penumbra game itself in <install folder>\redist (resources.cfg, DLLs, exe)
        if (-not (Test-Path (Join-Path $given 'resources.cfg')) -and (Test-Path (Join-Path $given 'redist\resources.cfg'))) {
            $given = Join-Path $given 'redist'
        }
        [IO.File]::WriteAllText($file, $given)
        return $given
    }
    if (Test-Path $file) { return ([IO.File]::ReadAllText($file)).Trim() }
    return ''
}

# ------------------------------------------------------------------------------------------------
Step 'Environment'

if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Fail 'no git in PATH (https://git-scm.com)' }
Ok "git: $((git --version) -join ' ')"
if (-not (Test-Path (Join-Path $Root '.git'))) { Fail "$Root is not a git repository: clone it (submodules), not an archive" }
# "dubious ownership": trust our repository and submodules, only for git inside this script
$safe = @($Root) + (@('hpl2-tdd', 'hpl2-amfp', 'hpl1', 'penumbra', 'libs\angelscript-2.7.1b', 'libs\newton-1.53', 'libs\sdl_image-1.2') |
    ForEach-Object { Join-Path $Museum $_ }) | ForEach-Object { $_ -replace '\\', '/' }
$env:GIT_CONFIG_COUNT = "$($safe.Count)"
for ($i = 0; $i -lt $safe.Count; $i++) {
    Set-Item "env:GIT_CONFIG_KEY_$i" 'safe.directory'
    Set-Item "env:GIT_CONFIG_VALUE_$i" $safe[$i]
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { Fail 'no vswhere.exe: install Visual Studio 2022+ with "Desktop development with C++"' }
$vsPath = & $vswhere -latest -products * -version '[17.0,' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { Fail 'no Visual Studio 2022+ with the C++ component (MSVC x86/x64)' }
$vsVersion = & $vswhere -latest -products * -version '[17.0,' -property installationVersion
$vsMajor = [int]($vsVersion.Split('.')[0])
Ok "$(& $vswhere -latest -products * -version '[17.0,' -property displayName): $vsPath"
$cmake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path $cmake)) {
    $c = Get-Command cmake -ErrorAction SilentlyContinue
    if (-not $c) { Fail 'no CMake: in Visual Studio Installer add "C++ CMake tools for Windows"' }
    $cmake = $c.Source
}
# the generator of this Visual Studio ("Visual Studio 17 2022", "Visual Studio 18 2026")
$gen = (& $cmake --help) | ForEach-Object { if ($_ -match "^\*?\s*(Visual Studio $vsMajor \d{4})") { $matches[1] } } | Select-Object -First 1
if (-not $gen) { Fail "the CMake at $cmake does not know Visual Studio $vsMajor - update the C++ CMake tools" }
Ok "CMake: $cmake ($gen, Win32)"

# ------------------------------------------------------------------------------------------------
Step 'Sources'

$subs = @()
foreach ($e in @('hpl2-tdd', 'hpl2-amfp')) { if ($want[$e]) { $subs += "museum/$e" } }
if ($want['hpl1']) {
    $subs += @('museum/hpl1', 'museum/penumbra', 'museum/libs/angelscript-2.7.1b', 'museum/libs/newton-1.53', 'museum/libs/sdl_image-1.2')
    if (-not $want['hpl2-tdd']) { $subs += 'museum/hpl2-tdd' }      # its dependencies.zip: SDL 1.2, Cg, OpenAL, OALWrapper
}
$a = @('-C', $Root, 'submodule', 'update', '--init', '--checkout', '--force')
if ($NoFetch) { $a += '--no-fetch' }
if ((Run 'git' ($a + @('--') + $subs)) -ne 0) { Fail 'git submodule update failed' }
foreach ($s in $subs) { Reset-Submodule (Join-Path $Root $s) }

function Apply-Patches($tree, $dir) {
    if (-not (Test-Path $dir)) { return }
    foreach ($p in Get-ChildItem $dir -Filter '*.patch' | Sort-Object Name) {
        if ((Run 'git' @('-C', $tree, 'apply', '--ignore-whitespace', '--whitespace=nowarn', $p.FullName)) -ne 0) { Fail "patch $($p.Name) did not apply" }
        Ok "patch: $($p.Name)"
    }
}

function Get-AngelScript($ver) {
    # sdk\angelscript\source of the given version (official zip from angelcode.com), cached in deps\
    $dir = Join-Path $Root "deps\angelscript_$ver"
    $src = Join-Path $dir 'sdk\angelscript\source'
    if (Test-Path (Join-Path $src 'as_scriptengine.cpp')) { return $src }
    New-Item -ItemType Directory -Force $dir | Out-Null
    $zip = Join-Path $dir "angelscript_$ver.zip"
    $url = "https://www.angelcode.com/angelscript/sdk/files/angelscript_$ver.zip"
    Info "AngelScript $ver <- $url"
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip
    } catch { Fail "can't download $url ($($_.Exception.Message)). Put the zip at $zip and run again" }
    Expand-Archive -Force -Path $zip -DestinationPath $dir
    if (-not (Test-Path (Join-Path $src 'as_scriptengine.cpp'))) { Fail "unexpected layout of $zip (no sdk\angelscript\source)" }
    return $src
}

$built = @()

# ------------------------------------------------------------------------------------------------
foreach ($e in @('hpl2-tdd', 'hpl2-amfp')) {
    if (-not $want[$e]) { continue }
    Step "HPL2: $e"
    $tree = Join-Path $Museum $e
    Apply-Patches $tree (Join-Path $Root "hosts\hpl2\patches\$e")
    $deps = Join-Path $Build "$e\dependencies"
    if (-not (Test-Path (Join-Path $deps 'include\angelscript.h'))) {
        Info 'dependencies.zip -> build'
        if (Test-Path $deps) { Remove-Item -Recurse -Force $deps }
        Expand-Archive -Path (Join-Path $tree 'HPL2\dependencies.zip') -DestinationPath $deps
    }
    # AngelScript: the prebuilt angelscript.lib of dependencies.zip is from VS2010 (_MSC_VER 1600, LNK2038 with
    # newer compilers) - the same version from angelcode.com is built with the engine
    $asVer = (Select-String -Path (Join-Path $deps 'include\angelscript.h') -Pattern 'ANGELSCRIPT_VERSION_STRING\s+"([0-9.]+)"').Matches[0].Groups[1].Value
    $asSrc = Get-AngelScript $asVer
    $bdir = Join-Path $Build "$e\cmake"
    if ($Rebuild -and (Test-Path $bdir)) { Remove-Item -Recurse -Force $bdir }
    $log = Join-Path $Build "$e\build.log"
    $cfg = @('-S', (Join-Path $Root 'hosts\hpl2'), '-B', $bdir, '-G', $gen, '-A', 'Win32',
             "-DHPB_EXHIBIT=$e", "-DHPL2_ROOT=$(Join-Path $tree 'HPL2')", "-DHPL2_DEPS=$deps",
             '-DHPB_ANGELSCRIPT_FROM_SOURCE=ON', "-DHPB_ANGELSCRIPT_DIR=$asSrc")
    if ((Run $cmake $cfg) -ne 0) { Fail "CMake configure for $e failed" }
    Info "build, log: $log"
    $ErrorActionPreference = 'Continue'
    & $cmake --build $bdir --config $Config --target hplBridge -- /m /nologo /v:minimal "/flp:LogFile=$log;Verbosity=normal" | Out-Host
    $code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($code -ne 0) { Fail "build of $e failed. Send $log" }
    $exe = Join-Path $bdir "$Config\hplBridge.exe"
    if (-not (Test-Path $exe)) { Fail "no $exe after the build" }
    Ok "hplBridge.exe ($e)"

    $game = Game-Path $e $(if ($e -eq 'hpl2-tdd') { $TddGame } else { $AmfpGame })
    $rt = Join-Path $Runtime $e
    $bin = Join-Path $rt 'bin'
    New-Item -ItemType Directory -Force $bin, (Join-Path $rt 'hpb_scene') | Out-Null
    # a host started by Blender keeps bin\hplBridge.exe locked: the copy would fail and leave the old host
    $target = [IO.Path]::GetFullPath((Join-Path $bin 'hplBridge.exe'))
    Get-Process hplBridge -ErrorAction SilentlyContinue | Where-Object { $_.Path -and ([IO.Path]::GetFullPath($_.Path) -ieq $target) } | ForEach-Object {
        Warn "stopping the running host of $e (pid $($_.Id)): Blender starts it again on the next render"
        Stop-Process -Id $_.Id -Force; $_.WaitForExit(5000) | Out-Null
    }
    Copy-Item $exe $bin -Force
    $pdb = [IO.Path]::ChangeExtension($exe, '.pdb')
    if (Test-Path $pdb) { Copy-Item $pdb $bin -Force }
    if ($game -and (Test-Path (Join-Path $game 'resources.cfg'))) {
        # the libraries the game itself runs with (SDL2, DevIL, OpenAL, Newton, Ogg/Vorbis/Theora...)
        Get-ChildItem $game -Filter '*.dll' -File | Copy-Item -Destination $bin -Force
        Ok "runtime: $rt (game: $game)"
    } else {
        Warn "no game for $e yet: build.bat -Exhibit $e -$(if ($e -eq 'hpl2-tdd') { 'TddGame' } else { 'AmfpGame' }) ""<game folder>"""
        Warn 'the host needs the game folder: shaders (core\shaders), textures, maps and the DLLs come from it'
    }
    $built += $e
}

# ------------------------------------------------------------------------------------------------
if ($want['hpl1']) {
    Step 'HPL1: Penumbra: Overture'
    $game = Game-Path 'hpl1' $PenumbraGame
    if (-not $game -or -not (Test-Path (Join-Path $game 'resources.cfg'))) {
        Fail 'HPL1 is built against the DLLs of the installed game: build.bat -Exhibit hpl1 -PenumbraGame "<Penumbra Overture folder>"'
    }
    Ok "game: $game"
    $tree = Join-Path $Museum 'hpl1'
    Apply-Patches $tree (Join-Path $Root 'hosts\hpl1\patches')

    # --- deps\hpl1: headers --------------------------------------------------------------------
    $deps = Join-Path $Root 'deps\hpl1'
    $inc = Join-Path $deps 'include'
    $lib = Join-Path $deps 'lib'
    if (Test-Path $deps) { Remove-Item -Recurse -Force $deps }
    New-Item -ItemType Directory -Force $inc, $lib | Out-Null
    $tddZip = Join-Path $Museum 'hpl2-tdd\HPL2\dependencies.zip'
    $tddDeps = Join-Path $Build 'hpl1\dependencies-hpl2'
    if (-not (Test-Path (Join-Path $tddDeps 'include\SDL\SDL.h'))) {
        if (Test-Path $tddDeps) { Remove-Item -Recurse -Force $tddDeps }
        Expand-Archive -Path $tddZip -DestinationPath $tddDeps
    }
    foreach ($d in @('SDL', 'Cg', 'AL', 'ogg', 'vorbis')) { Copy-Item -Recurse -Force (Join-Path $tddDeps "include\$d") $inc }
    Copy-Item -Force (Join-Path $Museum 'libs\sdl_image-1.2\SDL_image.h') (Join-Path $inc 'SDL')
    $newtonSdk = Join-Path $Museum 'libs\newton-1.53\DLL\NewtonSDK\1.53'
    Copy-Item -Force (Join-Path $newtonSdk 'Newton.h') $inc
    $oal = Join-Path $tddDeps 'OALWrapper'
    $asDir = Join-Path $Museum 'libs\angelscript-2.7.1b\dependencies_sources\angelscript-2.7.1b\sdk\angelscript'
    Ok 'headers: SDL 1.2, SDL_ttf, Cg, OpenAL, Ogg/Vorbis (dependencies.zip), SDL_image 1.2, Newton 1.53'

    # --- deps\hpl1: import libraries from the game's DLLs ---------------------------------------
    $msvc = Get-ChildItem (Join-Path $vsPath 'VC\Tools\MSVC') -Directory | Sort-Object { [version]$_.Name } | Select-Object -Last 1
    $tools = @('Hostx64\x86', 'Hostx86\x86') | ForEach-Object { Join-Path $msvc.FullName "bin\$_" } |
             Where-Object { Test-Path (Join-Path $_ 'lib.exe') } | Select-Object -First 1
    if (-not $tools) { Fail "no lib.exe/dumpbin.exe for x86 in $($msvc.FullName)" }
    $dumpbin = Join-Path $tools 'dumpbin.exe'
    $libexe = Join-Path $tools 'lib.exe'
    # what HPL1 links, by DLL name; fallback - an import library of the same DLL from dependencies.zip / Newton SDK
    $parts = [ordered]@{
        'SDL'        = @('^SDL\.dll$',          (Join-Path $tddDeps 'lib\win32\SDL.lib'))
        'SDL_image'  = @('^SDL_image\.dll$',    $null)
        'SDL_ttf'    = @('^SDL_ttf\.dll$',      (Join-Path $tddDeps 'lib\win32\SDL_ttf.lib'))
        'cg'         = @('^cg\.dll$',           (Join-Path $tddDeps 'lib\win32\cg.lib'))
        'cgGL'       = @('^cgGL\.dll$',         (Join-Path $tddDeps 'lib\win32\cgGL.lib'))
        'newton'     = @('^newton\.dll$',       (Join-Path $newtonSdk 'dll\Newton.lib'))
        'OpenAL32'   = @('^OpenAL32\.dll$',     (Join-Path $tddDeps 'lib\win32\OpenAL32.lib'))
        'ogg'        = @('^(lib)?ogg(-\d+)?\.dll$', (Join-Path $tddDeps 'lib\win32\libogg.lib'))
        'vorbis'     = @('^(lib)?vorbis(-\d+)?\.dll$', (Join-Path $tddDeps 'lib\win32\libvorbis.lib'))
        'vorbisfile' = @('^(lib)?vorbisfile(-\d+)?\.dll$', (Join-Path $tddDeps 'lib\win32\libvorbisfile.lib'))
    }
    $dlls = Get-ChildItem $game -Filter '*.dll' -File
    foreach ($name in $parts.Keys) {
        $dll = $dlls | Where-Object { $_.Name -match $parts[$name][0] } | Select-Object -First 1
        if ($dll) {
            $names = New-Object System.Collections.Generic.List[string]
            foreach ($line in (& $dumpbin /nologo /exports $dll.FullName)) {
                if ($line -match '^\s+\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)') { $names.Add($matches[1]) }
                elseif ($line -match '^\s+\d+\s+[0-9A-Fa-f]+\s+(\S+)\s+\(forwarded') { $names.Add($matches[1]) }
            }
            if ($names.Count -eq 0) { Fail "no exports read from $($dll.FullName)" }
            $def = Join-Path $deps "$name.def"
            $text = "LIBRARY `"$($dll.Name)`"`r`nEXPORTS`r`n" + (($names | ForEach-Object { "    $_" }) -join "`r`n") + "`r`n"
            [IO.File]::WriteAllText($def, $text)
            if ((Run $libexe @('/nologo', "/def:$def", '/machine:x86', "/out:$(Join-Path $lib "$name.lib")")) -ne 0) { Fail "lib /def for $($dll.Name) failed" }
            Ok "$name.lib <- $($dll.Name) ($($names.Count) exports)"
        } elseif ($parts[$name][1] -and (Test-Path $parts[$name][1])) {
            Copy-Item -Force $parts[$name][1] (Join-Path $lib "$name.lib")
            Warn "$name.lib: no such DLL in the game folder - import library from $(Split-Path $parts[$name][1] -Parent)"
        } else {
            Fail "the game folder has no DLL for $name (pattern $($parts[$name][0]))"
        }
    }
    # Exp files of lib /def are not needed
    Get-ChildItem $lib -Filter '*.exp' | Remove-Item -Force

    # --- build ------------------------------------------------------------------------------
    $bdir = Join-Path $Build 'hpl1\cmake'
    if ($Rebuild -and (Test-Path $bdir)) { Remove-Item -Recurse -Force $bdir }
    $log = Join-Path $Build 'hpl1\build.log'
    $cfg = @('-S', (Join-Path $Root 'hosts\hpl1'), '-B', $bdir, '-G', $gen, '-A', 'Win32',
             "-DHPL1_ROOT=$tree", "-DHPL1_DEPS=$deps", "-DOALWRAPPER_DIR=$oal", "-DANGELSCRIPT_DIR=$asDir")
    if ((Run $cmake $cfg) -ne 0) { Fail 'CMake configure for hpl1 failed' }
    Info "build, log: $log"
    $ErrorActionPreference = 'Continue'
    & $cmake --build $bdir --config $Config --target hplBridge -- /m /nologo /v:minimal "/flp:LogFile=$log;Verbosity=normal" | Out-Host
    $code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($code -ne 0) { Fail "build of hpl1 failed. Send $log" }
    $exe = Join-Path $bdir "$Config\hplBridge.exe"
    if (-not (Test-Path $exe)) { Fail "no $exe after the build" }
    Ok 'hplBridge.exe (hpl1)'

    $rt = Join-Path $Runtime 'hpl1'
    $bin = Join-Path $rt 'bin'
    New-Item -ItemType Directory -Force $bin, (Join-Path $rt 'hpb_scene') | Out-Null
    Copy-Item $exe $bin -Force
    $pdb = [IO.Path]::ChangeExtension($exe, '.pdb')
    if (Test-Path $pdb) { Copy-Item $pdb $bin -Force }
    $dlls | Copy-Item -Destination $bin -Force
    Ok "runtime: $rt (game: $game)"
    $built += 'hpl1'
}

# ------------------------------------------------------------------------------------------------
Step 'Add-on'
$addonZip = Join-Path $Runtime 'hpl_bridge.zip'
New-Item -ItemType Directory -Force $Runtime | Out-Null
if (Test-Path $addonZip) { Remove-Item $addonZip }
Compress-Archive -Path (Join-Path $Root 'addon\hpl_bridge\*') -DestinationPath $addonZip
Ok "add-on: $addonZip"

Step 'Done'
foreach ($e in $built) { Info "$e : $(Join-Path $Runtime "$e\bin\hplBridge.exe")" }
Info "Blender: install $addonZip; in its preferences Runtime folder = $Runtime; Render Engine = HPL (museum)."
