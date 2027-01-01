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

$previous = $env:PREVIOUS
$digests = @{
    '48-32' = 'c63a104ff4f6b5d9e95bed90e4c7a8de50778fb8864dbc5b0d683d7dfe9a7798'
    '48-64' = '08c4f7ba09102950cd22823dd7a015e6e6689fa7bb364f1d2205013d453519b2'
    '45-32' = '4f947ff9116259ef54cd217b1da43ff605db3290a6303766b37009403eb3386a'
    '45-64' = 'fe125a937b8ea08a68bb7bb78e0db4c9bc1bcb94163e4dbdc7c08ae02129e87e'
    '46-32' = 'dc6b2486e6972553d108d78c9e2f68470aa1a44e6c9eed3d08a98750d81530dc'
    '47-32' = '0946ac66ff134befe7ab30c442c6ca9b8e6e2e3a2d3f9dc9a900de0264667e78'
    '47-64' = '71a5b69a5c17d1605ca921ce745a93498ec34597522edba24c95cbc10afd4cb2'
    '46-64' = '4b5dc48baf8d8a6d0e21abe5865817c0dc40462a3a5c33a15eab420a9d19982c'
}
$digest = $digests["$previous-$bits"]
if (!$digest) { throw 'Unknown upgrade fixture' }
$old = Get-Installer $previous $bits $digest
$root = if ($bits -eq 32) { [Environment]::GetFolderPath('ProgramFilesX86') } else { $env:ProgramFiles }
$arch = if ($bits -eq 32) { 'x86' } else { 'x64' }
$version = $env:LMC_VERSION
$new = (Resolve-Path "lmc-$version-win-setup.exe").Path
$reference = Join-Path $env:RUNNER_TEMP 'expected-binaries'
Expand-Archive "lan-messenger-windows-$arch.zip" -DestinationPath $reference
$expectedHash = (Get-FileHash "$reference\lmc.exe").Hash
$dir=Join-Path $root 'LAN Messenger'
$exe=Join-Path $dir 'lmc.exe'
$key=$keys[[int]($bits -eq 64)]
$appKey = if ($bits -eq 32) { 'HKLM:\SOFTWARE\WOW6432Node\LAN Messenger\LAN Messenger' } else { 'HKLM:\SOFTWARE\LAN Messenger\LAN Messenger' }
if (Test-Path $dir) { throw 'Unexpected install folder' }
Invoke-Checked $old '/S'
Confirm-Version "1.4.0.$previous"
$original=(Get-FileHash $exe).Hash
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

if (!$before) { throw 'Expected existing firewall rules' }
if ($previous -in '46','47') {
    # Simulate an unrelated reader that outlives the main process and observer.
    # Deny writes until Setup exits. A lock timeout must leave the old version intact.
    $lock = [IO.File]::Open($exe,'Open','Read','Read')
    try {
        $setup = Start-Process -FilePath $new -ArgumentList '/S' -WindowStyle Hidden -PassThru
        if (!$setup.WaitForExit(120000) -or $setup.ExitCode -eq 0) { throw 'Expected bounded failure on locked image' }
        if (!$running.WaitForExit(15000)) { throw 'Old application did not close' }
        Confirm-Version "1.4.0.$previous"
        if ((Get-FileHash $exe).Hash -ne $original) { throw 'Locked executable changed' }
        Confirm-Groups
        if ((Get-RuleSnapshot $exe) -ne $before) { throw 'Firewall changed on failed upgrade' }
        Write-Host 'PASS locked file rejected without registering a new version'
    } finally { $lock.Dispose() }
    $running = Start-Client
}

Invoke-Checked $new '/S'
if (!$running.WaitForExit(15000)) { throw 'Old application still running' }
Confirm-Version $version
if ((Get-FileHash $exe).Hash -ne $expectedHash -or $expectedHash -eq $original) {
    throw 'Installed image does not match the new architecture-specific build'
}
if ((Get-RuleSnapshot $exe) -ne $before) { throw 'Firewall rules changed during upgrade' }
Confirm-Groups
Write-Host "PASS live upgrade 1.4.0.$previous to $version ($bits bit), executable matches ZIP"
$running=Start-Client
Invoke-Checked $exe '/silent /term /quit'
if (!$running.WaitForExit(15000)) { throw 'Updated client still running' }
Confirm-Groups
if ((Get-RuleSnapshot $exe) -ne $before) { throw 'Firewall rules changed after restart' }
Write-Host 'PASS restart, groups, firewall settings'
