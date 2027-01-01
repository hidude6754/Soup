# Turns logo.svg into app.ico, logo.png and glyph.png. Needs Microsoft Edge.
Add-Type -AssemblyName System.Drawing
$o = $PSScriptRoot; $big = [IO.File]::ReadAllText("$o\logo.svg")
$sizes = 16,20,24,32,40,48,64,128,256; $tmp = Join-Path $env:TEMP 'soup-icon'; New-Item -ItemType Directory -Force $tmp | Out-Null
function Put($svg,$x,$y,$n) { $svg -replace '^<svg ', "<svg style='position:absolute;left:${x}px;top:${y}px' width='$n' height='$n' " }
$h = Put $big 0 0 1024
$h += Put (($big -replace "<rect width='256' height='256' rx='58' fill='#000'/>","<rect width='256' height='256' fill='#000'/>") -replace "viewBox='0 0 256 256'","viewBox='18 18 222 222'") 1030 0 512
$x = 0; $at = @{}; foreach ($s in $sizes) { $at[$s] = $x; $h += Put $big $x 1030 $s; $x += $s + 6 }
[IO.File]::WriteAllText("$tmp\i.html", "<!DOCTYPE html><meta charset=utf-8><body style='margin:0'>$h")
$edge = "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe"
Start-Process $edge -ArgumentList '--headless=new','--disable-gpu','--hide-scrollbars','--force-device-scale-factor=1','--default-background-color=00000000','--window-size=1560,1400',"--user-data-dir=`"$tmp\p`"","--screenshot=`"$tmp\i.png`"","`"file:///$("$tmp\i.html" -replace '\\','/')`"" -Wait
$all = New-Object Drawing.Bitmap "$tmp\i.png"; $fmt = [Drawing.Imaging.PixelFormat]::Format32bppArgb; $png = [Drawing.Imaging.ImageFormat]::Png
function Cut($x,$y,$n) { $all.Clone((New-Object Drawing.Rectangle $x,$y,$n,$n), $fmt) }
(Cut 0 0 1024).Save("$o\logo.png", $png)
# glyph: white artwork only, brightness becomes transparency
$g = Cut 1030 0 512; $r = New-Object Drawing.Rectangle 0,0,512,512; $k = $g.LockBits($r,'ReadWrite',$fmt); $b = New-Object byte[] (512*512*4)
[Runtime.InteropServices.Marshal]::Copy($k.Scan0,$b,0,$b.Length); for ($i=0;$i -lt $b.Length;$i+=4) { $b[$i+3]=$b[$i]; $b[$i]=255; $b[$i+1]=255; $b[$i+2]=255 }
[Runtime.InteropServices.Marshal]::Copy($b,0,$k.Scan0,$b.Length); $g.UnlockBits($k); $g.Save("$o\glyph.png", $png)
$frames = @(); foreach ($s in $sizes) {
  $c = Cut $at[$s] 1030 $s; $m = New-Object IO.MemoryStream
  if ($s -ge 256) { $c.Save($m, $png) } else {
    $f = New-Object IO.BinaryWriter $m; $f.Write([uint32]40); $f.Write([int]$s); $f.Write([int]($s*2)); $f.Write([uint16]1); $f.Write([uint16]32); $f.Write([uint32]0); $f.Write([uint32]($s*$s*4)); $f.Write((New-Object byte[] 16))
    for ($y=$s-1;$y -ge 0;$y--) { for ($x=0;$x -lt $s;$x++) { $f.Write([int]$c.GetPixel($x,$y).ToArgb()) } }
    $f.Write((New-Object byte[] ([int]([Math]::Ceiling($s/32.0)*4*$s))))
  }
  $frames += ,@($s, $m.ToArray())
}
$m = New-Object IO.MemoryStream; $f = New-Object IO.BinaryWriter $m; $f.Write([uint16]0); $f.Write([uint16]1); $f.Write([uint16]$frames.Count); $off = 6 + 16*$frames.Count
foreach ($q in $frames) { $v=[byte]($q[0] -band 255); $f.Write($v); $f.Write($v); $f.Write([uint16]0); $f.Write([uint16]1); $f.Write([uint16]32); $f.Write([uint32]$q[1].Length); $f.Write([uint32]$off); $off += $q[1].Length }
foreach ($q in $frames) { $f.Write([byte[]]$q[1]) }
[IO.File]::WriteAllBytes("$o\app.ico", $m.ToArray()); $all.Dispose()
