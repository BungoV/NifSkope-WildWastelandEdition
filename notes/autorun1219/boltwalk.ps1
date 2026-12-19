# Walk the lightning schedule on the clouds' pinned clock until a cloud-to-ground strike draws its channel (Wave 282D).
# usage: boltwalk.ps1 -Start 123.593 [-Max 8] [-Extra @{ WW_X='1' }] [-Tag bolt]
param([double]$Start = 120, [int]$Max = 8, [hashtable]$Extra = @{}, [string]$Tag = 'bolt', [string]$Exe = 'E:\Projects\NifskopeWildWastelandEdition\release\FusionSkope.exe')
Set-Location E:\Projects\NifskopeWildWastelandEdition
$t = $Start
for ($i = 0; $i -lt $Max; $i++) {
  $e = @{WW_CELL_OPEN='X:/Programs/Steam/steamapps/common/Fallout 4/Data/Fallout4.esm|Commonwealth|-15,17|1';WW_CELL_DATAROOT='X:/Programs/Steam/steamapps/common/Fallout 4/Data';WW_RENDER_CENTER='-60200,73500,6350';WW_RENDER_DIST='20';WW_RENDER_FOV='70';WW_RENDER_VIEW='5';WW_RENDER_PITCH='3';WW_RENDER_CLEAN='1';WW_LOOKDEV_CLOUDTIME=("{0:F3}" -f $t);WW_CELL_FARLOD_SWAYTIME='1';WW_ATMO='3';WW_ATMO_AP='1';WW_CLOUDVOL='3';WW_CLOUDMAP='3';WW_LOOKDEV_WEATHER='CommonwealthGSRadstorm';WW_LOOKDEV_HOUR='14'}
  foreach ($k in $Extra.Keys) { $e[$k] = $Extra[$k] }
  $out = "E:\trash\gcc_tmp\${Tag}_$i.png"
  & .\notes\autorun1219\shot.ps1 -Nif (Resolve-Path tests\fixtures\empty.wwcell).Path -Out $out -Env $e -TimeoutSec 240 -Exe $Exe | Out-Null
  $line = (Select-String -Path "$([IO.Path]::ChangeExtension($out,'.log')).err" -Pattern 'volclouds bolt: .*' | Select -Last 1).Matches[0].Value
  Write-Output ("t={0:F3} {1} -> {2}" -f $t, $line, $out)
  if ($line -match 'channel at') { break }
  # in a flash nextS is that flash's strike: step past it (1 s) to the dark, which names the next one
  if ($line -match 'in-cloud strike at ([0-9.]+) s') { $t = [Math]::Max([double]$Matches[1] + 1.0, $t + 1.0) }
  elseif ($line -match 'next strike ([0-9.]+) s') { $t = [double]$Matches[1] + 0.01 } else { break }
}
