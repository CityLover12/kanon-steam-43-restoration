param(
    [string]$GppPath = "",
    [switch]$Deploy,
    [string]$GameDir = ""
)

$ErrorActionPreference = 'Stop'
$proj = $PSScriptRoot

if (-not $GppPath) {
    $cmd = Get-Command g++ -ErrorAction SilentlyContinue
    if ($cmd) {
        $GppPath = $cmd.Source
    } elseif (Test-Path 'C:\msys64\ucrt64\bin\g++.exe') {
        $GppPath = 'C:\msys64\ucrt64\bin\g++.exe'
    } elseif (Test-Path 'C:\msys64\mingw64\bin\g++.exe') {
        $GppPath = 'C:\msys64\mingw64\bin\g++.exe'
    }
}

if (-not $GppPath -or -not (Test-Path $GppPath)) {
    Write-Error "MinGW-w64 g++.exe not found. Add g++ to PATH or pass -GppPath <path\to\g++.exe>."
    exit 1
}

$gppDir = Split-Path -Parent $GppPath
$env:PATH = "$gppDir;$env:PATH"

$outDir = Join-Path $proj 'build'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$outDll = Join-Path $outDir 'd3d11.dll'

$sources = @(
    (Join-Path $proj 'src\exports.S'),
    (Join-Path $proj 'src\dllmain.cpp'),
    (Join-Path $proj 'src\config.cpp'),
    (Join-Path $proj 'src\border_renderer.cpp'),
    (Join-Path $proj 'src\cg_hook.cpp'),
    (Join-Path $proj 'src\d3d11.def')
)

Write-Output "Building $outDll using $GppPath ..."
& $GppPath -O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-delete-non-virtual-dtor -shared `
    -static -static-libgcc -static-libstdc++ `
    -o $outDll @sources `
    -luuid -lole32 -lwindowscodecs -luser32 -lkernel32

if ($LASTEXITCODE -ne 0) {
    Write-Error "Build failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

Write-Output "Build succeeded: $outDll ($((Get-Item $outDll).Length) bytes)"

# Optional PE export & import verification (requires Node.js on Windows)
if (Get-Command node -ErrorAction SilentlyContinue) {
    node -e "
const fs = require('fs');
function parsePE(p) {
  const b = fs.readFileSync(p);
  const pe = b.readUInt32LE(0x3C), ns = b.readUInt16LE(pe+6), os = b.readUInt16LE(pe+20), so = pe+24+os;
  const secs = [];
  for (let i=0;i<ns;i++) { const o=so+i*40; secs.push({vs:b.readUInt32LE(o+8),va:b.readUInt32LE(o+12),rs:b.readUInt32LE(o+16),raw:b.readUInt32LE(o+20)}); }
  const r2r = r => { for (const s of secs) if (r>=s.va && r<s.va+Math.max(s.vs,s.rs)) return r-s.va+s.raw; return -1; };
  const cs = r => { const a=r2r(r); if(a<0) return ''; let e=a; while(b[e]) e++; return b.toString('ascii',a,e); };
  const er = r2r(b.readUInt32LE(pe+24+112));
  const nn = b.readUInt32LE(er+24), nr = r2r(b.readUInt32LE(er+32)), or = r2r(b.readUInt32LE(er+36)), ob = b.readUInt32LE(er+16);
  const exports = new Map();
  for (let i=0;i<nn;i++) exports.set(cs(b.readUInt32LE(nr+i*4)), b.readUInt16LE(or+i*2)+ob);
  const imports = [];
  let dr = r2r(b.readUInt32LE(pe+24+112+8));
  while (dr >= 0) { const nr2 = b.readUInt32LE(dr+12); if (!nr2) break; imports.push(cs(nr2)); dr += 20; }
  return {exports, imports};
}
const sys = parsePE('C:/Windows/System32/d3d11.dll');
const ours = parsePE('$($outDll -replace '\\','/')');
let missing = 0;
for (const [name, ord] of sys.exports) {
  if (ours.exports.get(name) !== ord) { console.error('MISMATCH:', name, 'sys=@'+ord, 'ours=@'+ours.exports.get(name)); missing++; }
}
console.log('Export check: ' + ours.exports.size + '/' + sys.exports.size + ' matched, mismatches=' + missing);
console.log('Imports:', ours.imports.join(', '));
const bad = ours.imports.filter(d => /d3d11|winpthread|libgcc|libstdc/i.test(d));
if (bad.length > 0) { console.error('FORBIDDEN IMPORTS:', bad.join(', ')); process.exit(1); }
if (missing > 0) process.exit(1);
"
    if ($LASTEXITCODE -ne 0) { exit 1 }
}

if ($Deploy) {
    if (-not $GameDir) {
        $candidates = @(
            'C:\Program Files (x86)\Steam\steamapps\common\Kanon',
            'D:\Steam\steamapps\common\Kanon',
            'D:\SteamLibrary\steamapps\common\Kanon'
        )
        foreach ($c in $candidates) {
            if (Test-Path (Join-Path $c 'Kanon.exe')) { $GameDir = $c; break }
        }
    }
    if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir 'Kanon.exe'))) {
        Write-Error "Kanon.exe not found. Pass -GameDir '<path\to\Kanon>'."
        exit 1
    }
    Copy-Item -Force $outDll (Join-Path $GameDir 'd3d11.dll')
    Write-Output "Deployed -> $(Join-Path $GameDir 'd3d11.dll')"
}
