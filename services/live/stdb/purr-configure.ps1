# Stores the PurrNet secret key in the bwlive database (docs/spec/purr-accounts.md).
#   .\purr-configure.ps1 [-Database bulwark-live] [-Server maincloud]
# Asks for the key without showing it, so it lands in no file or history.
# Run as the database owner (spacetime login). An empty key turns linking off.
param([string]$Database = "bulwark-live", [string]$Server = "maincloud",
      [string]$Backend = "https://backend.purrnet.dev")
$secure = Read-Host "PurrNet secret key (sk_..., not shown)" -AsSecureString
$key = [System.Net.NetworkCredential]::new("", $secure).Password
# Windows PowerShell 5.1 drops inner quotes when calling programs; 7.3+ doesn't.
function J([string]$s) {
    if ($PSVersionTable.PSVersion -ge [version]"7.3") { return '"' + $s + '"' }
    return '\"' + $s + '\"'
}
spacetime call --server $Server $Database purr_configure (J $Backend) (J $key) (J "production") | Out-Null
$key = $null; $secure = $null
spacetime call --server $Server $Database purr_check
