# Windows ships the .NET Framework compiler and WPF. No SDK or package restore.
param([Parameter(Mandatory)][string]$Destination)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$framework = Join-Path $env:SystemRoot 'Microsoft.NET\Framework64\v4.0.30319'
$source = Join-Path $root 'src\launcher'
[IO.Directory]::CreateDirectory($Destination) | Out-Null
$Destination = (Resolve-Path -LiteralPath $Destination).Path

# The three planes of the launcher logo as a multi-resolution Windows icon.
Add-Type -AssemblyName System.Drawing
$icon = Join-Path $Destination 'SyPlay3D.ico'
$sizes = 16,24,32,48,64,128,256
$images = foreach ($size in $sizes) {
    $bmp = [Drawing.Bitmap]::new($size,$size)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.ScaleTransform($size/44.0,$size/44.0)
    $g.TranslateTransform(1,5)
    foreach ($shape in @(
        @{Color='#646DFF'; Points=0,11,24,17,24,34,0,28}
        @{Color='#318EF3'; Points=8,5,32,11,32,28,8,22}
        @{Color='#64F3D0'; Points=17,0,41,6,41,23,17,17}
        @{Color='#0B2336'; Points=25,6,34,13,25,16}
    )) {
        $brush = [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml($shape.Color))
        $points = for ($i=0; $i -lt $shape.Points.Count; $i+=2) {
            [Drawing.Point]::new($shape.Points[$i],$shape.Points[$i+1])
        }
        $g.FillPolygon($brush,[Drawing.Point[]]$points)
        $brush.Dispose()
    }
    $g.Dispose()
    $png = [IO.MemoryStream]::new()
    $bmp.Save($png,[Drawing.Imaging.ImageFormat]::Png)
    ,$png.ToArray()
    $bmp.Dispose()
    $png.Dispose()
}
$writer = [IO.BinaryWriter]::new([IO.File]::Create($icon))
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$sizes.Count)
    $offset = 6+16*$sizes.Count
    for ($i=0; $i -lt $sizes.Count; $i++) {
        $writer.Write([byte]($sizes[$i]%256))
        $writer.Write([byte]($sizes[$i]%256))
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$images[$i].Length)
        $writer.Write([uint32]$offset)
        $offset += $images[$i].Length
    }
    foreach ($image in $images) { $writer.Write([byte[]]$image) }
} finally { $writer.Dispose() }

$options = @('/nologo','/platform:x64','/optimize+','/utf8output','/codepage:65001','/warnaserror+',
    "/lib:$framework\WPF",'/reference:PresentationCore.dll,PresentationFramework.dll,WindowsBase.dll,System.Xaml.dll,System.Web.Extensions.dll,System.Windows.Forms.dll,Microsoft.CSharp.dll',
    "$source\Games.cs","$source\Addon.cs","$source\ReShadeNews.cs","$source\Profiles.cs",
    "/resource:$root\profiles\official.txt,official.txt",
    "/resource:$source\Launcher.xaml,Launcher.xaml","/resource:$source\locales\fr.json,fr.json",
    "$source\Locale.cs","$source\Runtime.cs","$source\Session.cs","$source\Launcher.cs",
    "$source\OwnViews.cs","$source\GameIni.cs","$source\Manage.cs",
    "$source\Library.cs","$source\Artwork.cs","$source\Gamepad.cs","$source\Chrome.cs",
    "$source\Glasses.cs","$source\LeapTool.cs","$source\LeiaSettings.cs",
    "$root\src\oled\ShutterOptions.cs","$root\src\oled\Oled.cs","$root\src\oled\Texts.cs",
    "$root\src\oled\Model.cs","$root\src\oled\Engine.cs","/resource:$root\src\oled\Oled.xaml,Oled.xaml")
$plugin = Join-Path $Destination 'sylc_jeux3d.addon64'
if (Test-Path -LiteralPath $plugin -PathType Leaf) {
    $stamp = Join-Path $Destination 'SyPlay3D.plugin.sha256'
    [IO.File]::WriteAllText($stamp, (Get-FileHash -LiteralPath $plugin -Algorithm SHA256).Hash)
    $options += "/resource:$stamp,SyPlay3D.plugin.sha256"
}
& "$framework\csc.exe" /target:winexe "/win32icon:$icon" "/out:$Destination\SyPlay3D.exe" @options
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& "$framework\csc.exe" /target:exe /main:SyPlay.LauncherChecks "/out:$Destination\SyPlayTests.exe" @options "$root\tests\LauncherChecks.cs"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& "$framework\csc.exe" /target:exe /main:SyPlay.Oled.OledChecks "/out:$Destination\SyPlayOLEDTests.exe" @options "$root\tests\OledChecks.cs" "/resource:$root\tests\oled_journal.txt,oled_journal.txt"
exit $LASTEXITCODE
