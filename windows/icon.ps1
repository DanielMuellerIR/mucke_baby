# Das vorhandene öffentliche App-Icon in die Größen des Windows-Containers einbetten.
param([string]$Source, [string]$Destination)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$image = [Drawing.Image]::FromFile($Source)
$writer = [IO.BinaryWriter]::new([IO.File]::Create($Destination))
try {
    $sizes = 16, 24, 32, 48, 64, 128, 256
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$sizes.Count)
    $offset = 6 + 16 * $sizes.Count
    $payload = foreach ($size in $sizes) {
        $bitmap = [Drawing.Bitmap]::new($image, $size, $size)
        $stream = [IO.MemoryStream]::new()
        try {
            $bitmap.Save($stream, [Drawing.Imaging.ImageFormat]::Png)
            $writer.Write([byte]($size % 256))
            $writer.Write([byte]($size % 256))
            $writer.Write([uint16]0)
            $writer.Write([uint16]1)
            $writer.Write([uint16]32)
            $writer.Write([int]$stream.Length)
            $writer.Write([int]$offset)
            $offset += $stream.Length
            ,$stream.ToArray()
        } finally { $bitmap.Dispose(); $stream.Dispose() }
    }
    foreach ($bytes in $payload) { $writer.Write([byte[]]$bytes) }
} finally { $writer.Dispose(); $image.Dispose() }
