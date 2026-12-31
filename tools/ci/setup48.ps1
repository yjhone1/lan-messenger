$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:LMC_RUNNER -ne 'github-hosted' -or !$IsWindows) { throw 'Requires a disposable Windows runner' }
$bits = [int]$env:BITS
function Get-Installer($Version,$Type,$Digest) {
    $name = "lmc-1.4.0.$Version-win$Type.exe"
    $file = Join-Path $env:RUNNER_TEMP $name
    curl.exe -fsSL --retry 3 --max-time 150 -o $file "https://github.com/yjhone1/m-management/releases/download/v1.4.0.$Version/$name"
    if ($LASTEXITCODE -or (Get-FileHash $file).Hash -ne $Digest) { throw "Digest mismatch: $name" }
    Write-Host "PASS release SHA256 $name"
    return $file
}
function Invoke-Checked($file,$params,$expected=0) {
    $p=Start-Process -FilePath $file -ArgumentList $params -WindowStyle Hidden -PassThru
    if (!$p.WaitForExit(120000) -or $p.ExitCode -ne $expected) { throw "Unexpected exit $($p.ExitCode) for $file $params" }
}
function Confirm-Version($version) {
    $meta=(Get-Item $exe).VersionInfo
    $actual="$($meta.FileMajorPart).$($meta.FileMinorPart).$($meta.FileBuildPart).$($meta.FilePrivatePart)"
    $reg=Get-ItemProperty $key
    if ((Get-ItemProperty $appKey).Version -ne $version) { throw 'Application registry version mismatch' }
    Write-Host "Check $version actual=$actual registry=$($reg.DisplayVersion) hash=$((Get-FileHash $exe).Hash)"
    if ($actual -ne $version -or $reg.DisplayVersion -ne $version -or $reg.InstallLocation -ne $dir) { throw "Version/path mismatch: $actual $($reg.DisplayVersion)" }
    Write-Host "PASS binary and registry $actual ($bits bit)"
}
$group = Join-Path $env:LOCALAPPDATA 'LAN Messenger\LAN Messenger\group.cfg'
$keys = @('HKLM:\SOFTWARE\WOW6432Node', 'HKLM:\SOFTWARE') | ForEach-Object {
    "$_\Microsoft\Windows\CurrentVersion\Uninstall\LAN Messenger"
}
if ((Test-Path $group) -or (Test-Path $keys[0]) -or (Test-Path $keys[1])) { throw 'Expected a clean runner.' }

$digest = if($bits -eq 32){'c63a104ff4f6b5d9e95bed90e4c7a8de50778fb8864dbc5b0d683d7dfe9a7798'}else{'08c4f7ba09102950cd22823dd7a015e6e6689fa7bb364f1d2205013d453519b2'}
$old = Get-Installer 48 $bits $digest
$root = if ($bits -eq 32) { [Environment]::GetFolderPath('ProgramFilesX86') } else { $env:ProgramFiles }
$dir=Join-Path $root 'LAN Messenger'
$exe=Join-Path $dir 'lmc.exe'
$key=$keys[[int]($bits -eq 64)]
$appKey = if ($bits -eq 32) { 'HKLM:\SOFTWARE\WOW6432Node\LAN Messenger\LAN Messenger' } else { 'HKLM:\SOFTWARE\LAN Messenger\LAN Messenger' }
if (Test-Path $dir) { throw 'Unexpected install folder' }
Invoke-Checked $old '/S'
Confirm-Version "1.4.0.48"
$body=@'
[Groups]
1\Group=AAA111
1\GroupName=LabFirst
2\Group=BBB222
2\GroupName=LabSecond
3\Group=1CD75C10048C4E65F6082539A32DC111
3\GroupName=Default
size=3
[GroupMap]
1\User=LabPeer1
1\Group=AAA111
1\LastNameShown=Tester1
2\User=LabPeer2
2\Group=BBB222
2\LastNameShown=Tester2
size=2
'@
$body=$body.Replace("`r","")+"`n"
$sum=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::ASCII.GetBytes($body))).ToLowerInvariant()
[IO.File]::WriteAllText($group,";lmc-roster-v1 $sum`n$body",[Text.Encoding]::ASCII)
Copy-Item $group "$group.bak" -Force
"TEST_EXE=$exe" | Out-File $env:GITHUB_ENV -Encoding utf8 -Append
"TEST_ROSTER=$group" | Out-File $env:GITHUB_ENV -Encoding utf8 -Append
"TEST_MONITOR=$pwd\tools\ci\view48.ps1" | Out-File $env:GITHUB_ENV -Encoding utf8 -Append
