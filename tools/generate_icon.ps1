# Generates src/ui/micmonitor.ico with 16/32/48 px PNG entries (Vista+ ICO).
# Kept in the repo so the binary asset is reproducible.

Add-Type -AssemblyName System.Drawing

$blue = [System.Drawing.Color]::FromArgb(255, 0, 120, 215)

function New-MicBitmap([int]$size) {
    $bitmap = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $graphics.Clear([System.Drawing.Color]::Transparent)

    $k = $size / 32.0
    $brush = New-Object System.Drawing.SolidBrush($blue)
    $pen = New-Object System.Drawing.Pen($blue, [single][Math]::Max(1.0, 2.0 * $k))

    # Microphone capsule.
    $graphics.FillEllipse($brush, [single](11 * $k), [single](3 * $k), [single](10 * $k), [single](12 * $k))
    $graphics.FillRectangle($brush, [single](11 * $k), [single](9 * $k), [single](10 * $k), [single](8 * $k))

    # Stand.
    $graphics.DrawArc($pen, [single](8 * $k), [single](11 * $k), [single](16 * $k), [single](13 * $k), 0, 180)
    $graphics.DrawLine($pen, [single](16 * $k), [single](24 * $k), [single](16 * $k), [single](28 * $k))
    $graphics.DrawLine($pen, [single](12 * $k), [single](28 * $k), [single](20 * $k), [single](28 * $k))

    $graphics.Dispose()
    $pen.Dispose()
    $brush.Dispose()
    return $bitmap
}

$images = New-Object System.Collections.ArrayList
foreach ($size in 16, 32, 48) {
    $bitmap = New-MicBitmap $size
    $stream = New-Object System.IO.MemoryStream
    $bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
    [void]$images.Add(@{ Size = $size; Data = $stream.ToArray() })
    $stream.Dispose()
    $bitmap.Dispose()
}

$output = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\src\ui\micmonitor.ico'))
$fileStream = [System.IO.File]::Open($output, [System.IO.FileMode]::Create)
$writer = New-Object System.IO.BinaryWriter($fileStream)

$writer.Write([UInt16]0)                  # reserved
$writer.Write([UInt16]1)                  # type: icon
$writer.Write([UInt16]$images.Count)

$offset = 6 + 16 * $images.Count
foreach ($image in $images) {
    $writer.Write([byte]$image.Size)      # width (0 would mean 256)
    $writer.Write([byte]$image.Size)      # height
    $writer.Write([byte]0)                # palette colors
    $writer.Write([byte]0)                # reserved
    $writer.Write([UInt16]1)              # color planes
    $writer.Write([UInt16]32)             # bits per pixel
    $writer.Write([UInt32]$image.Data.Length)
    $writer.Write([UInt32]$offset)
    $offset += $image.Data.Length
}
foreach ($image in $images) {
    $writer.Write($image.Data)
}

$writer.Flush()
$writer.Dispose()
$fileStream.Dispose()

Write-Output "Wrote $output"
