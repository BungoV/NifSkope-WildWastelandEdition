# MCP1 gate: launch MY OWN FusionSkope (scoped INI, off-primary, free port, no render shot), run mcp_verify.py
# against it, stop only that process. usage: mcp_verify.ps1 [-Nif <abs>]
param(
  [Parameter(Mandatory)] [string]$Nif,	# a COPY of a NIF with 2+ NiControllerSequences (X01_Torso_Tesla_VFX.nif was used)
  [string]$Exe = 'E:\Projects\NifskopeWildWastelandEdition\release\FusionSkope.exe'
)
$ErrorActionPreference = 'Stop'
$cfg = Join-Path (Split-Path $Exe) 'config\NifTools'
$scope = 'mcp' + [guid]::NewGuid().ToString('N').Substring(0,6)
$tmp = Join-Path $cfg "NifSkope 2.0 $scope.ini"
Copy-Item (Join-Path $cfg 'NifSkope 2.0.ini') $tmp
$u = New-Object Net.Sockets.UdpClient(0); $Port = $u.Client.LocalEndPoint.Port; $u.Close()
$envAll = @{ WW_SETTINGS_SCOPE = $scope; WW_WINDOW_AT = '3880,40'; WW_RENDER_SHOT = $null }
$saved = @{}
foreach ($k in $envAll.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $envAll[$k]) }
$log = "E:\trash\gcc_tmp\mcp_verify_app.log"
try {
  $p = Start-Process -FilePath $Exe -ArgumentList @('--port', "$Port", "`"$Nif`"") -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err" -WorkingDirectory (Split-Path $Exe)
} finally {
  foreach ($k in $envAll.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
}
Write-Output "app pid $($p.Id) port $Port scope $scope"
Start-Sleep -Seconds 12
python "E:\Projects\NifskopeWildWastelandEdition\notes\autorun1219\mcp_verify.py" $Port
if (-not $p.WaitForExit(20000)) { Stop-Process -Id $p.Id -Force; Write-Output "app did not quit: stopped pid $($p.Id)" }
Start-Sleep -Milliseconds 300
Move-Item $tmp "E:\trash\$(Split-Path $tmp -Leaf).$([DateTime]::Now.Ticks)" -ErrorAction SilentlyContinue
Write-Output "app exit $($p.ExitCode)"
