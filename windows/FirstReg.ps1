$ErrorActionPreference = 'Stop'
$directory = (Get-Location).ProviderPath
$accounts = Join-Path $directory 'config\users.txt'
if (!(Test-Path -LiteralPath (Join-Path $directory 'adchppd.exe') -PathType Leaf) -or
    !(Test-Path -LiteralPath (Split-Path $accounts) -PathType Container)) {
    throw 'Run FirstReg from the ADCH++ program directory.'
}

Write-Host 'Stop the hub before creating its first administrator account.'
Write-Host "This will replace all registrations in $accounts."
if ((Read-Host 'Type Y to continue') -ne 'Y') { return }

$nick = Read-Host 'Admin nickname'
if ([string]::IsNullOrWhiteSpace($nick) -or $nick -match '[\s\p{Cc}]') { throw 'Enter a nickname without whitespace or control characters.' }
$level = 0
if (![int]::TryParse((Read-Host 'Admin user level'), [ref]$level) -or $level -lt 1) { throw 'Enter a positive whole-number level.' }
$password = Read-Host 'Admin password' -AsSecureString
$temporary = Join-Path (Split-Path $accounts) ([IO.Path]::GetRandomFileName())
try {
    if ($password.Length -eq 0) { throw 'Enter a password.' }
    $pointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($password)
    try {
        $account = @{
            nick = $nick
            password = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($pointer)
            level = $level
            regby = $nick
            regtime = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
        }
        $contents = ConvertTo-Json -InputObject @($account) -Compress
        [IO.File]::WriteAllText($temporary, $contents, [Text.UTF8Encoding]::new($false))
    } finally {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($pointer)
    }
    if ([IO.File]::Exists($accounts)) {
        [IO.File]::Replace($temporary, $accounts, "$accounts.tmp")
    } else {
        [IO.File]::Move($temporary, $accounts)
    }
} finally {
    $password.Dispose()
    [IO.File]::Delete($temporary)
}
Write-Host 'Admin account saved.'
