# Exercise the packaged installers only on an ephemeral Windows GitHub runner.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:LMC_RUNNER -ne 'github-hosted' -or !$IsWindows) {
    throw 'This test requires a disposable GitHub-hosted Windows runner.'
}
function Invoke-SetupTest([string]$File, [string]$Arguments) {
    $process = Start-Process -FilePath $File -ArgumentList $Arguments -WindowStyle Hidden -PassThru
    if (!$process.WaitForExit(120000) -or $process.ExitCode -ne 0) { throw "Installer failed or timed out: $File" }
}
function Get-RuleSnapshot([string]$Exe) {
    $rules = (New-Object -ComObject HNetCfg.FwPolicy2).Rules
    $rules | Where-Object { $_.ApplicationName -eq $Exe } |
        Select-Object Name,ApplicationName,Direction,Profiles,Protocol,Enabled,Action,LocalPorts,RemoteAddresses |
        Sort-Object Name,Protocol | ConvertTo-Json -Compress
}

$group = Join-Path $env:LOCALAPPDATA 'LAN Messenger\LAN Messenger\group.cfg'
$keys = @('HKLM:\SOFTWARE\WOW6432Node', 'HKLM:\SOFTWARE') | ForEach-Object {
    "$_\Microsoft\Windows\CurrentVersion\Uninstall\LAN Messenger"
}
if ((Test-Path $group) -or (Test-Path $keys[0]) -or (Test-Path $keys[1])) { throw 'Expected a clean runner.' }
$version = $env:LMC_VERSION
foreach ($bits in 32,64) {
    $root = if ($bits -eq 32) { ${env:ProgramFiles(x86)} } else { $env:ProgramFiles }
    $dir = Join-Path $root 'LAN Messenger'
    $exe = Join-Path $dir 'lmc.exe'
    $key = $keys[ [int]($bits -eq 64) ]
    if (Test-Path $dir) { throw "Unexpected existing folder: $dir" }
    Invoke-SetupTest "$PWD\lmc-$version-win$bits.exe" '/S'
    if ((Get-ItemProperty $key).InstallLocation -ne $dir) { throw 'Unexpected install location.' }
    $original = (Get-FileHash $exe).Hash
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
    Set-Content -LiteralPath $group -Encoding ascii -Value "[Groups]`n1\Group=test`n1\GroupName=Team`nsize=1"
    $hash = (Get-FileHash $group).Hash
    Set-ItemProperty $key DisplayVersion '1.4.0.45'
    Invoke-SetupTest "$PWD\lmc-$version-win-setup.exe" '/S'
    $updated = Get-ItemProperty $key
    if ($updated.DisplayVersion -ne $version -or $updated.InstallLocation -ne $dir -or
        (Get-FileHash $exe).Hash -ne $original -or (Get-FileHash $group).Hash -ne $hash -or
        (Get-RuleSnapshot $exe) -ne $before) { throw "Upgrade changed $bits-bit installation, groups or firewall policy." }
    Write-Host "PASS $bits-bit in-place upgrade: executable, path, group and firewall rules preserved"
    if ($bits -eq 32) {
        Invoke-SetupTest "$dir\uninst.exe" "/S _?=$dir"
        if (Test-Path $key) { throw 'Fixture uninstall failed.' }
    }
}
