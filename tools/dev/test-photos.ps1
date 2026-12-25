# The photos of the Gallery2 tests (tests/e2e/data/media/photo-*.jpg), drawn here:
#   powershell -File tools/dev/test-photos.ps1 tests/e2e/data/media
# 1280x960 JPEGs of four plain quarters with the EXIF data of a camera. The portrait one is turned
# by its orientation (6) and has a block of one-pixel stripes: reduced by two they become grey, so
# black and white ones on the screen prove that the full resolution is drawn.
param([Parameter(Mandatory = $true)][string]$Out)
Add-Type -AssemblyName System.Drawing
function Set-ExifText($img, $like, [int]$id, [string]$text) {
  $like.Id = $id; $like.Type = 2; $b = [Text.Encoding]::ASCII.GetBytes($text + "`0"); $like.Value = $b; $like.Len = $b.Length
  $img.SetPropertyItem($like)
}
function New-Photo([string]$file, [int]$w, [int]$h, $colors, [int]$orientation, [string]$date, [bool]$stripes) {
  $bmp = New-Object System.Drawing.Bitmap $w, $h, ([System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $i = 0
  foreach ($y in 0, ($h / 2)) { foreach ($x in 0, ($w / 2)) {
    $brush = New-Object System.Drawing.SolidBrush ([System.Drawing.ColorTranslator]::FromHtml($colors[$i])); $i++
    $g.FillRectangle($brush, [int]$x, [int]$y, [int]($w / 2), [int]($h / 2)) } }
  if ($stripes) {
    for ($x = 320; $x -lt 448; $x++) {
      $brush = if ($x % 2) { [System.Drawing.Brushes]::Black } else { [System.Drawing.Brushes]::White }
      $g.FillRectangle($brush, $x, 160, 1, 128)
    }
  }
  $g.Dispose()
  $item = [Runtime.Serialization.FormatterServices]::GetUninitializedObject([System.Drawing.Imaging.PropertyItem])
  Set-ExifText $bmp $item 0x010F "AnyAndroid"
  Set-ExifText $bmp $item 0x0110 "Mire"
  Set-ExifText $bmp $item 0x0132 $date
  Set-ExifText $bmp $item 0x9003 $date
  $item.Id = 0x0112; $item.Type = 3; $item.Value = [byte[]]($orientation, 0); $item.Len = 2; $bmp.SetPropertyItem($item)
  $codec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq 'image/jpeg' }
  $p = New-Object System.Drawing.Imaging.EncoderParameters 1
  $p.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality, [long]90)
  $bmp.Save($file, $codec, $p); $bmp.Dispose()
}
New-Photo "$Out\photo-paysage.jpg" 1280 960 @('#D32F2F', '#388E3C', '#1976D2', '#FBC02D') 1 "2026:12:20 10:30:00" $false
New-Photo "$Out\photo-portrait.jpg" 1280 960 @('#7B1FA2', '#0097A7', '#F57C00', '#5D4037') 6 "2026:12:21 16:45:00" $true
