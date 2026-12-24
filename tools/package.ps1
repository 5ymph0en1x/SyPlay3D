# Only the explicitly listed runtime and documentation enter the Windows release.
[CmdletBinding()]
param([switch]$SkipBuild, [string]$Destination, [switch]$RequireSignature, [string]$Build = 'build')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
# -Build: another folder CMake has built in, with -SkipBuild.
if ($Build -ne 'build' -and -not $SkipBuild) { throw 'Use -Build with -SkipBuild.' }
$made = Join-Path $root $Build
$bin = Join-Path $made 'Release'
if (-not $SkipBuild) {
    & (Join-Path $root 'build.ps1') -Config Release
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    # Validate that this build actually has the adapter target. A DLL left
    # over from an older SDK-enabled build is not sufficient.
    cmake --build "$root\build" --config Release --target SyPlayLeiaSR -- /nr:false /v:minimal /nologo
    if ($LASTEXITCODE) { throw 'The SyPlay release requires the native Windows x64 LeiaSR SDK. See docs/BUILDING.md.' }
}
$files = [ordered]@{
    'SyPlay3D.exe' = "$bin\SyPlay3D.exe"
    'README.txt' = "$root\docs\beta\README.txt"
    'SHUTTER.md' = "$root\docs\SHUTTER.md"
    'LICENSE' = "$root\LICENSE"
    'NOTICES.txt' = "$root\docs\beta\NOTICES.txt"
    'ReShade-LICENSE.txt' = "$root\docs\beta\ReShade-LICENSE.txt"
    'ReShade-6.9.1-LICENSE.txt' = "$root\docs\beta\ReShade-6.9.1-LICENSE.txt"
    'LeiaSR-License.txt' = "$made\LeiaSR-License.txt"
    'runtime/SyPlayLeiaSR.dll' = "$bin\SyPlayLeiaSR.dll"
    'runtime/ReShade64.dll' = "$root\third_party\reshade\ReShade64.dll"
    'runtime/ReShade64-6.9.1.dll' = "$root\third_party\reshade\ReShade64-6.9.1.dll"
    'runtime/sj3d_decisions.exe' = "$bin\sj3d_decisions.exe"
    'runtime/sj3d_engine.exe' = "$bin\sj3d_engine.exe"
    'runtime/sj3d_ocr.exe' = "$bin\sj3d_ocr.exe"
    'runtime/sj3d_autocalibrate.exe' = "$bin\sj3d_autocalibrate.exe"
    'runtime/sj3d_source.exe' = "$bin\sj3d_source.exe"
    'runtime/SyPlayLeap.exe' = "$bin\SyPlayLeap.exe"
    'runtime/leap/emitter.img' = "$root\src\leap\firmware\emitter.img"
    'runtime/SyPlay3D.addon64' = "$bin\sylc_jeux3d.addon64"
}
if ((Get-FileHash -LiteralPath $files['runtime/ReShade64.dll']).Hash -ne
        '0CEE63F9C9F13F3AC909C5B4903F4DBB4B719A7AB3B4F13B0DEAF83C814B94F7' -or
    (Get-FileHash -LiteralPath $files['runtime/ReShade64-6.9.1.dll']).Hash -ne
        'DF86E94E6ED75C8CC19866A33064CA6467E6122F8BCDB595F8D234241540852B') {
    throw 'Unexpected ReShade runtime. Check the x64 full add-on builds.'
}
# A newer ReShade is worth knowing before a release. No answer never stops one.
& (Join-Path $PSScriptRoot 'reshade_news.ps1')
# Pin the reviewed SDK notice and both Optical Flow headers. Updating a
# dependency requires reviewing its terms before changing these digests.
# The two Leap Motion programs are pinned as well: the image SyPlayLeap.exe carries
# and writes, and the emitter the engine loads. Their sources are in firmware/leap.
$reviewed = @{
    'src\leap\firmware\leap_slot0-libre.img' = 'DD49F30AA34A68F1C3915FBD9148F62FD5D6581BA412984438561FD62E8C1CF8'
    'src\leap\firmware\emitter.img' = '1E1C7224746FBB6B52AC81DF7FCF4736B5B199D6333952DC2264C9EF0939C906'
    "$Build\LeiaSR-License.txt" = '5731FEC81DE781EA8668CC4FAE8CF01D355CF6F24CDF0D3967F9FDFCC54F7968'
    'third_party\nvof\nvOpticalFlowCommon.h' = 'F133879F7ADD54D42D71F5D7839A05962AF7AAA3620909E3CBFBECE77119D30F'
    'third_party\nvof\nvOpticalFlowD3D11.h' = '4721A36321591E6882E68AD342F5113A64E6C55F066B563E205FD9CC1A91CAE3'
}
foreach ($entry in $reviewed.GetEnumerator()) {
    if ((Get-FileHash -LiteralPath (Join-Path $root $entry.Key) -Algorithm SHA256).Hash -ne $entry.Value) {
        throw "Unreviewed dependency or notice: $($entry.Key)"
    }
}
$signing = 'These binaries are not signed. Verify the SHA-256 of the archive before opening it.'
if ($RequireSignature) {
    $signer = $null
    foreach ($path in $files.Keys) {
        if ($path -notmatch '\.(exe|dll|addon64)$' -or $path -like 'runtime/ReShade*') { continue }
        $signature = Get-AuthenticodeSignature -LiteralPath $files[$path]
        if ($signature.Status -ne 'Valid' -or !$signature.SignerCertificate) {
            throw "Missing or untrusted Authenticode signature on $path"
        }
        if (!$signer) { $signer = $signature.SignerCertificate.Thumbprint }
        if ($signer -ne $signature.SignerCertificate.Thumbprint) { throw "Different signer on $path" }
    }
    $signing = "All SyPlay3D executables, the adapter and the capture add-on passed Authenticode verification. Certificate thumbprint $signer."
}
# The launcher's embedded list is the only source of author-approved profiles.
foreach ($line in Get-Content -LiteralPath "$root\profiles\official.txt") {
    if (!$line -or $line.StartsWith('#')) { continue }
    if ($line -notmatch '^[1-9]\d*\|([^\\/:*?"<>|]+)\.exe\|([A-F0-9]{64})$') {
        throw "Invalid entry in profiles/official.txt"
    }
    $name = $Matches[1] + '.ini'
    $hash = $Matches[2]
    $file = Join-Path "$root\profiles" $name
    if ((Get-FileHash -LiteralPath $file).Hash -ne $hash) { throw "Profile changed since approval: $name" }
    $files["runtime/profiles/$name"] = $file
}
foreach ($shader in 'autocorrect','colour','embedded_hud','framegen','guide','inertia','interface','interface_lift','layers','markers','pack','relief','scene','sequential','side_by_side','steady') {
    $files["runtime/shaders/$shader.hlsl"] = "$root\shaders\$shader.hlsl"
}
$cache = "$made\CMakeCache.txt"
if ((Test-Path -LiteralPath $cache) -and
    (Select-String -LiteralPath $cache -Pattern '^SYPLAY_CUDA:BOOL=(ON|TRUE|1|YES|Y)$' -Quiet)) {
    $files['runtime/shaders/cuda_gap.hlsl'] = "$root\shaders\cuda_gap.hlsl"
}
foreach ($file in $files.Values) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
    $bytes = [IO.File]::ReadAllBytes($file)
    foreach ($enc in [Text.Encoding]::ASCII,[Text.Encoding]::Unicode) {
        $text = $enc.GetString($bytes)
        if ($text.Contains($root) -or $text.Contains($env:USERPROFILE)) { throw "Private path in $file" }
    }
}
$release = (Get-Item -LiteralPath $files['SyPlay3D.exe']).VersionInfo.ProductVersion
if ($release -ne '0.7.0') { throw "Expected SyPlay3D 0.7.0. Rebuild the launcher before packaging." }
if ($files.Keys | Where-Object { $_ -match '\.exe$' -and $_ -notmatch '^(SyPlay3D\.exe|runtime/[^/]+\.exe)$' }) {
    throw "Only SyPlay3D.exe may be distributed outside runtime."
}
$version = "SyPlay3D-$release-win64"
$out = if ($Destination) {
    [IO.Path]::GetFullPath($Destination,$root)
} else {
    Join-Path (Split-Path -Parent $root) "SyPlay3D-Releases\$release"
}
# The version section doubles as the GitHub release body. Keep it self-contained.
$changelog = Get-Content -Raw -Encoding utf8 -LiteralPath "$root\CHANGELOG.md"
$heading = [regex]::Escape($release)
$notes = [regex]::Match($changelog,"(?ms)^## $heading\r?\n(.*?)(?=^## |\z)").Groups[1].Value.Trim()
if (!$notes) { throw "Missing release notes for $release in CHANGELOG.md" }
$dir = Join-Path $root ("build\validation été " + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($dir) | Out-Null
$zip = Join-Path $dir "$version.zip"
$archive = [IO.Compression.ZipFile]::Open($zip,'Create')
try {
    foreach ($item in $files.GetEnumerator()) {
        [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$item.Value,
            ('SyPlay3D/' + $item.Key),'Optimal') | Out-Null
    }
} finally { $archive.Dispose() }
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$dir)
$unpacked = Join-Path $dir 'SyPlay3D'
foreach ($item in $files.GetEnumerator()) {
    if ((Get-FileHash -LiteralPath (Join-Path $unpacked $item.Key)).Hash -ne
        (Get-FileHash -LiteralPath $item.Value).Hash) { throw "Bad copy of $($item.Key)" }
}
# This test binary is deliberately outside the archive.
Copy-Item -LiteralPath "$bin\SyPlayTests.exe" -Destination $unpacked
& "$unpacked\SyPlayTests.exe" --integration --preview
if ($LASTEXITCODE) { throw "Extracted package failed validation" }
Copy-Item -LiteralPath "$bin\SyPlayOLEDTests.exe" -Destination $unpacked
& "$unpacked\SyPlayOLEDTests.exe" --render (Join-Path $dir 'oled-pages')
if ($LASTEXITCODE) { throw "Shutter glasses calibration checks failed" }
[IO.Directory]::CreateDirectory($out) | Out-Null
Copy-Item -LiteralPath $zip -Destination $out
$hash = (Get-FileHash -LiteralPath "$out\$version.zip" -Algorithm SHA256).Hash
"$hash  $version.zip" | Set-Content -LiteralPath "$out\$version.zip.sha256" -Encoding ascii
@"
$notes

### Verify your download

$signing

Run this in PowerShell from the download folder and compare the result with the SHA-256 below or the accompanying checksum file.

~~~powershell
(Get-FileHash -LiteralPath .\$version.zip -Algorithm SHA256).Hash
~~~

~~~text
$hash
~~~
"@ | Set-Content -LiteralPath "$out\SyPlay3D-$release.md" -Encoding utf8
"Verified $($files.Count) files in $out\$version.zip"
"SHA-256 $hash"
