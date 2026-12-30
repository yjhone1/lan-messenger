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
    Write-Host "Check $version actual=$actual registry=$($reg.DisplayVersion) hash=$((Get-FileHash $exe).Hash)"
    if ($actual -ne $version -or $reg.DisplayVersion -ne $version -or $reg.InstallLocation -ne $dir) { throw "Version/path mismatch: $actual $($reg.DisplayVersion)" }
    Write-Host "PASS binary and registry $actual ($bits bit)"
}
function Start-Client {
    $p=Start-Process -FilePath $exe -ArgumentList '/silent' -WindowStyle Hidden -PassThru
    Start-Sleep -Seconds 8
    if ($p.HasExited) { throw "App exited early: $($p.ExitCode)" }
    Invoke-Checked $exe '/inst' 1
    return $p
}
function Confirm-Groups {
    foreach ($f in $group, "$group.bak") {
        $s=Get-Content -Raw -LiteralPath $f
        foreach ($entry in '1\GroupName=LabFirst','2\GroupName=LabSecond','1\Group=AAA111','2\Group=BBB222','1\User=LabPeer1','2\User=LabPeer2') {
            if (!$s.Contains($entry)) { throw "Lost roster field $entry" }
        }
        $map=($s -split '\[GroupMap\]')[-1]
        if (!$map.Contains('1\Group=AAA111') -or !$map.Contains('2\Group=BBB222')) { throw 'Membership changed' }
        if (!$s.Contains('[GroupMap]') -or !$s.Contains('[Groups]')) { throw 'missing roster sections' }
    }
    Write-Host 'PASS group order, membership and backup'
}
function Get-RuleSnapshot([string]$Exe) {
    $rules = (New-Object -ComObject HNetCfg.FwPolicy2).Rules
    $rules | Where-Object { $_.ApplicationName -eq $Exe } |
        Select-Object Name,ApplicationName,Direction,Profiles,Protocol,Enabled,Action,LocalPorts,RemoteAddresses |
        Sort-Object Name,Protocol,Action,Profiles | ConvertTo-Json -Compress
}

$group = Join-Path $env:LOCALAPPDATA 'LAN Messenger\LAN Messenger\group.cfg'
$keys = @('HKLM:\SOFTWARE\WOW6432Node', 'HKLM:\SOFTWARE') | ForEach-Object {
    "$_\Microsoft\Windows\CurrentVersion\Uninstall\LAN Messenger"
}
if ((Test-Path $group) -or (Test-Path $keys[0]) -or (Test-Path $keys[1])) { throw 'Expected a clean runner.' }

if ($bits -eq 32) {
    $old=Get-Installer 45 '32' '4f947ff9116259ef54cd217b1da43ff605db3290a6303766b37009403eb3386a'
    $root=[Environment]::GetFolderPath('ProgramFilesX86')
} else {
    $old=Get-Installer 45 '64' 'fe125a937b8ea08a68bb7bb78e0db4c9bc1bcb94163e4dbdc7c08ae02129e87e'
    $root=$env:ProgramFiles
}
$new=Get-Installer 46 '-setup' '9a50000792c28c0a0540a4479369e4f0652ec800df07a50e1b545ba0c254f95e'
$dir=Join-Path $root 'LAN Messenger'
$exe=Join-Path $dir 'lmc.exe'
$key=$keys[[int]($bits -eq 64)]
if (Test-Path $dir) { throw 'Unexpected install folder' }
Invoke-Checked $old '/S'
Confirm-Version '1.4.0.45'
$original=(Get-FileHash $exe).Hash
$rules = (New-Object -ComObject HNetCfg.FwPolicy2).Rules
foreach ($proto in 'TCP','UDP') {
    $rule = $rules.Item("LAN Messenger (Setup - Private $proto)")
    if ($rule.ApplicationName -ne $exe -or !$rule.Enabled -or $rule.Profiles -ne 2) { throw "Missing private $proto rule" }
    if ($proto -eq 'UDP') { $rule.Enabled = $false }
}
# Include a legacy public block and a disabled allow. Never grant public access.
foreach ($proto in 6,17) {
    $rule = New-Object -ComObject HNetCfg.FWRule
    $rule.Name = 'LAN Messenger'
    $rule.ApplicationName = $exe
    $rule.Protocol = $proto
    $rule.Profiles = 4
    $rule.Direction = 1
    $rule.Action = [int]($proto -eq 17)
    $rule.Enabled = ($proto -eq 6)
    $rules.Add($rule)
}
$rule = $null
$rules = $null
$before = Get-RuleSnapshot $exe
if (($before | ConvertFrom-Json).Count -lt 4) { throw 'Incomplete firewall fixture.' }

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
$running=Start-Client
Confirm-Groups
$before=Get-RuleSnapshot $exe
if ($env:APP_STATE -eq 'closed') {
    Invoke-Checked $exe '/silent /term /quit'
    if (!$running.WaitForExit(15000)) { throw '45 still running' }
    Start-Sleep 10
}
Write-Host "UPGRADE $env:APP_STATE"
Get-Process lmc -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "Before: $($_.Id)" }
Invoke-Checked $new '/S'
if (!$running.WaitForExit(15000)) { throw '45 still running' }
Start-Sleep 5
Get-Process lmc -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "After: $($_.Id)" }
Write-Host "Firewall unchanged: $((Get-RuleSnapshot $exe) -eq $before)"
Confirm-Groups
Write-Host "Hash changed: $((Get-FileHash $exe).Hash -ne $original)"
$dup=Join-Path $env:RUNNER_TEMP 'version-copy.exe'
Copy-Item $exe $dup
Write-Host "Copy version: $((Get-Item $dup).VersionInfo.FileVersion)"
Confirm-Version '1.4.0.46'
if ((Get-FileHash $exe).Hash -eq $original) { throw 'Binary unchanged' }
if ((Get-RuleSnapshot $exe) -ne $before) { throw 'Firewall rules changed during upgrade' }
Confirm-Groups
Write-Host 'PASS running 45 closed, executable replaced, original firewall settings unchanged'
$running=Start-Client
Invoke-Checked $exe '/silent /term /quit'
if (!$running.WaitForExit(15000)) { throw '46 still running' }
Confirm-Groups
if ((Get-RuleSnapshot $exe) -ne $before) { throw 'Firewall rules changed after restart' }
Write-Host 'PASS restart 46, groups, firewall settings'
