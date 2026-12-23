# Read only. Use a hardware write blocker if the OS must not write to the card.
[CmdletBinding()]
param(
    [ValidatePattern('^[A-Za-z]$')][string]$Drive,
    [ValidatePattern('^[0-9a-fA-F]{16}$')][string]$RunId
)
$ErrorActionPreference = 'Stop'
if (-not $Drive) {
    Get-Volume | Where-Object { $_.DriveLetter -and $_.DriveType -eq 'Removable' } |
        Select-Object DriveLetter, FileSystem, Size, SizeRemaining, HealthStatus
    return
}
if (-not $RunId) { throw 'Provide -RunId from the selftest screen.' }
$volume = Get-Volume -DriveLetter $Drive
$root = "${Drive}:\switch\fs-selftest-$RunId"
foreach ($p in @("${Drive}:\switch", $root, "$root\report.log")) {
    if ((Get-Item -LiteralPath $p -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Refusing a reparse point' }
}
$header = Get-Content -LiteralPath "$root\report.log" -Encoding UTF8 -TotalCount 1
if (-not $header.StartsWith('Switch FS Selftest ') -or -not $header.Contains("sdmc:/switch/fs-selftest-$RunId")) { throw 'Unexpected report header' }
$volume | Select-Object DriveLetter, FileSystem, Size, SizeRemaining, HealthStatus, AllocationUnitSize
# Limit enumeration to the test boxes. Do not descend into the listed entries.
foreach ($box in Get-ChildItem -LiteralPath $root -Force -Directory) {
    if ($box.Name -notmatch '^[ns][0-9]{2}$' -or ($box.Attributes -band [IO.FileAttributes]::ReparsePoint)) { continue }
    $items = @(Get-ChildItem -LiteralPath $box.FullName -Force)
    [pscustomobject]@{ Box=$box.Name; Count=$items.Count; Names=($items.Name -join ' | ');
        Utf8=(($items | ForEach-Object { [BitConverter]::ToString([Text.Encoding]::UTF8.GetBytes($_.Name)) }) -join ' | ') }
}
