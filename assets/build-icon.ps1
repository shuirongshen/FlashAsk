# Developer-only. Rasterize the vector mark directly into the multi-resolution PE resource.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore
Add-Type -AssemblyName WindowsBase
[xml]$svg = Get-Content -Raw -LiteralPath "$PSScriptRoot\mark.svg"
$sizes = 16, 20, 24, 28, 32, 36, 40, 48, 64, 72, 96, 128, 256
$stream = [IO.MemoryStream]::new()
$ico = [IO.BinaryWriter]::new($stream)
$ico.Write([uint16]0)
$ico.Write([uint16]1)
$ico.Write([uint16]$sizes.Count)
$offset = 6 + 16*$sizes.Count
foreach ($n in $sizes) {
    $visual = [Windows.Media.DrawingVisual]::new()
    $dc = $visual.RenderOpen()
    $dc.PushTransform([Windows.Media.ScaleTransform]::new($n/64,$n/64))
    foreach ($path in $svg.svg.path) {
        $geometry = $path.d
        $brush = [Windows.Media.SolidColorBrush]::new([Windows.Media.ColorConverter]::ConvertFromString($path.fill))
        if ($n -le 20 -and $path.fill -eq '#FFFFFF') {
            $geometry = 'M 32 9 Q 37 27 55 32 Q 37 37 32 55 Q 27 37 9 32 Q 27 27 32 9 Z'
        }
        $dc.DrawGeometry($brush,$null,[Windows.Media.Geometry]::Parse($geometry))
    }
    $dc.Pop()
    $dc.Close()
    $bitmap = [Windows.Media.Imaging.RenderTargetBitmap]::new($n,$n,96,96,[Windows.Media.PixelFormats]::Pbgra32)
    $bitmap.Render($visual)
    $encoder = [Windows.Media.Imaging.PngBitmapEncoder]::new()
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($bitmap))
    $png = [IO.MemoryStream]::new()
    $encoder.Save($png)
    $ico.Write([byte]($n%256))
    $ico.Write([byte]($n%256))
    $ico.Write([uint16]0)
    $ico.Write([uint16]1)
    $ico.Write([uint16]32)
    $ico.Write([uint32]$png.Length)
    $ico.Write([uint32]$offset)
    $next = $stream.Position
    $stream.Position = $offset
    $ico.Write($png.ToArray())
    $offset = $stream.Position
    $stream.Position = $next
    if ($n -eq 256) { [IO.File]::WriteAllBytes("$PSScriptRoot\mark.png",$png.ToArray()) }
    $png.Dispose()
}
[IO.File]::WriteAllBytes("$PSScriptRoot\app.ico",$stream.ToArray())
$ico.Dispose()
