param([Parameter(Mandatory = $true)][string]$Version)
$ErrorActionPreference = 'Stop'
if ($Version -match '^(\d+)\.(\d+)\.(\d+)\.pr(\d+)$') {
    $numeric = "$($Matches[1]).$($Matches[2]).$($Matches[3]).$($Matches[4])"
} elseif ($Version -match '^\d+\.\d+\.\d+(?:\.\d+)?$') {
    $numeric = $Version
} else {
    throw "Unsupported LAN Messenger version: $Version"
}
$parts = @($numeric.Split('.') | ForEach-Object { [int]$_ })
if (@($parts | Where-Object { $_ -gt 65535 }).Count) { throw "Windows version component exceeds 65535" }
while ($parts.Count -lt 4) { $parts += 0 }
$parts -join '.'
