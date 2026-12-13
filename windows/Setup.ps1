# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.

#Requires -Version 5.1

<#
.SYNOPSIS
First-time setup for ADCH++ Experimental, with an IP helper for IPv4/IPv6 and HBRI.

.DESCRIPTION
Asks for every hub, network, TLS, plugin and policy option, then writes
adchpp.xml, Script.xml, HBRI.xml, RTF0.xml, BBS0.xml, settings.txt, the optional
text files and the first administrator account. Every file it replaces is copied
to a backup folder first.

.PARAMETER Answers
A file with one key=value answer per line. The $Keys list below contains the
supported names. Unanswered questions use defaults with -NonInteractive.

.PARAMETER NonInteractive
Never prompt: use the answers file, then defaults.

.PARAMETER IpHelper
Only analyze the network and print a recommendation; writes nothing.

.PARAMETER Force
Replace an existing administrator list without stopping.

.EXAMPLE
.\Setup.ps1

.EXAMPLE
.\Setup.ps1 -Answers hub.conf -NonInteractive

.EXAMPLE
.\Setup.ps1 -IpHelper
#>

[CmdletBinding()]
param(
    [string]$Answers,
    [switch]$NonInteractive,
    [switch]$IpHelper,
    [switch]$Force
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

$Keys = @(
    'program_dir', 'config_dir', 'script_dir', 'cert_dir',
    'hub_name', 'hub_description', 'log_enabled', 'log_file',
    'port', 'ipv4_enabled', 'ipv6_enabled', 'bind_address4', 'bind_address6', 'hub_address4', 'hub_address6',
    'tls_enabled', 'tls_generate', 'tls_common_name', 'tls_certificate', 'tls_private_key', 'tls_trusted_path', 'tls_min_version',
    'plugin_script', 'plugin_bloom', 'plugin_hbri', 'plugin_rtf0', 'plugin_bbs0',
    'script_bans', 'script_guard', 'script_op', 'script_bot', 'script_history', 'script_texts', 'script_community',
    'hbri_address4', 'hbri_address6', 'hbri_token_lifetime',
    'bbs0_max_posts', 'bbs0_post_interval', 'bbs0_max_subscriptions', 'bbs0_compact_every',
    'bbs0_board_name', 'bbs0_board_title', 'bbs0_board_description', 'bbs0_board_subscribe', 'bbs0_board_post',
    'owner', 'website', 'network', 'topic', 'max_users', 'allow_reg', 'allow_nick_change', 'op_level',
    'min_chat_level', 'min_download_level', 'min_main_chat_level', 'min_search_level',
    'announce_cfg', 'pass_in_list', 'send_version', 'bot_name', 'bot_description', 'bot_email',
    'history_max', 'history_default', 'history_connect',
    'advanced', 'max_command_size', 'buffer_size', 'max_buffer_size', 'overflow_timeout', 'overflow_limit',
    'disconnect_timeout', 'log_timeout',
    'motd', 'rules', 'about',
    'admin_create', 'admin_nick', 'admin_level', 'admin_password',
    'ip_lookup', 'install_service', 'open_firewall'
)

$script:Given = @{}        # from the answers file
$script:Value = @{}        # resolved values
$script:Interactive = -not $NonInteractive
# ADCHPP_SETUP_FORCE_INTERACTIVE lets the tests feed prompts through a pipe.
if ([Console]::IsInputRedirected -and -not $env:ADCHPP_SETUP_FORCE_INTERACTIVE) { $script:Interactive = $false }
$script:BackupDirectory = $null

function Write-Heading([string]$Text) { Write-Host ''; Write-Host "== $Text ==" }
function Stop-Setup([string]$Message) { throw $Message }

# ----- answers file -----------------------------------------------------------

function Read-AnswersFile([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { Stop-Setup "Cannot read answers file: $Path" }
    $number = 0
    foreach ($raw in [IO.File]::ReadAllLines((Resolve-Path -LiteralPath $Path).Path)) {
        $number++
        $line = $raw.TrimStart()
        if ($line -eq '' -or $line.StartsWith('#')) { continue }
        $split = $line.IndexOf('=')
        if ($split -lt 1) { Stop-Setup "${Path}:${number}: expected key=value" }
        $key = $line.Substring(0, $split).Trim()
        $value = $line.Substring($split + 1).Trim()
        if ($Keys -notcontains $key) { Stop-Setup "${Path}:${number}: unknown answer key '$key'" }
        $script:Given[$key] = $value
    }
}

# ----- validation -------------------------------------------------------------

function Test-HasControl([string]$Text) { return $Text -match '[\p{Cc}]' }

function Test-Ip4([string]$Text) {
    if ($Text -notmatch '^\d{1,3}(\.\d{1,3}){3}$') { return $false }
    foreach ($part in $Text.Split('.')) { if ([int]$part -gt 255) { return $false } }
    return $true
}

function Test-Ip6([string]$Text) {
    if ($Text -notmatch '^[0-9A-Fa-f:.]+$' -or $Text -notmatch ':' -or $Text -match ':::') { return $false }
    $compressed = $Text.Contains('::')
    if ($compressed -and $Text.IndexOf('::') -ne $Text.LastIndexOf('::')) { return $false }
    if ($Text.StartsWith(':') -and -not $Text.StartsWith('::')) { return $false }
    if ($Text.EndsWith(':') -and -not $Text.EndsWith('::')) { return $false }
    $groups = @($Text -split '::' | ForEach-Object { $_ -split ':' } | Where-Object { $_ -ne '' })
    $count = 0
    foreach ($group in $groups) {
        if ($group.Contains('.')) {
            if (-not (Test-Ip4 $group)) { return $false }
            $count += 2
        } else {
            if ($group -notmatch '^[0-9A-Fa-f]{1,4}$') { return $false }
            $count++
        }
    }
    if ($compressed) { return $count -le 7 }
    return $count -eq 8
}

function Test-Host([string]$Text) {
    if ($Text.Length -eq 0 -or $Text.Length -gt 253) { return $false }
    if ((Test-Ip4 $Text) -or (Test-Ip6 $Text)) { return $true }
    return $Text -match '^[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$'
}

# Returns $null when valid, otherwise a message.
function Test-Value([string]$Type, [string]$Text) {
    switch -Regex ($Type) {
        '^bool$' { if ($Text -notmatch '^[01]$') { return 'enter 1 or 0 (or y/n)' } }
        '^text$' { if (Test-HasControl $Text) { return 'control characters are not allowed' } }
        '^textreq$' { if ($Text -eq '' -or (Test-HasControl $Text)) { return 'enter some text without control characters' } }
        '^name$' { if ($Text -eq '' -or $Text -match '\s' -or (Test-HasControl $Text)) { return 'enter a name without whitespace or control characters' } }
        '^host$' { if (-not (Test-Host $Text)) { return 'enter an IP address or a host name' } }
        '^hostopt$' { if ($Text -ne '' -and -not (Test-Host $Text)) { return 'enter an IP address or host name, or leave empty' } }
        '^ip4$' { if (-not (Test-Ip4 $Text)) { return 'enter an IPv4 address such as 192.0.2.10' } }
        '^ip6$' { if (-not (Test-Ip6 $Text)) { return 'enter an IPv6 address such as 2001:db8::10' } }
        '^path$' { if ($Text -eq '' -or (Test-HasControl $Text)) { return 'enter a path' } }
        '^perm$' { if ('guest', 'registered', 'operator', 'superuser', 'owner', 'none' -notcontains $Text) { return 'use guest, registered, operator, superuser, owner or none' } }
        '^int:' {
            $range = $Type.Substring(4).Split(':')
            $min = [long]$range[0]; $max = [long]$range[1]
            $parsed = 0L
            if ($Text -notmatch '^-?\d{1,15}$' -or -not [long]::TryParse($Text, [ref]$parsed) -or $parsed -lt $min -or $parsed -gt $max) {
                return "enter a whole number from $min to $max"
            }
        }
        default { throw "internal error: unknown type $Type" }
    }
    return $null
}

# ----- prompting --------------------------------------------------------------

function ConvertTo-BoolText([string]$Text) {
    switch ($Text.ToLowerInvariant()) {
        { $_ -in 'y', 'yes', 'true', '1', 'on' } { return '1' }
        { $_ -in 'n', 'no', 'false', '0', 'off' } { return '0' }
        default { return $Text }
    }
}

function Ask([string]$Key, [string]$Prompt, $Default, [string]$Type) {
    $default = [string]$Default
    if ($script:Given.ContainsKey($Key)) {
        $text = $script:Given[$Key]
        if ($Type -eq 'bool') { $text = ConvertTo-BoolText $text }
        $problem = Test-Value $Type $text
        if ($problem) { Stop-Setup "Answer '$Key': $problem" }
        $script:Value[$Key] = $text
        return
    }
    if (-not $script:Interactive) {
        $problem = Test-Value $Type $default
        if ($problem) { Stop-Setup "Default for '$Key' is not valid: $problem" }
        $script:Value[$Key] = $default
        return
    }
    $shown = $default
    if ($Type -eq 'bool') { if ($default -eq '1') { $shown = 'Y/n' } else { $shown = 'y/N' } }
    while ($true) {
        $text = Read-Host "$Prompt [$shown]"
        if ($null -eq $text) { Stop-Setup 'Input ended; use -Answers and -NonInteractive for unattended runs.' }
        if ($text -eq '') { $text = $default }
        if ($Type -eq 'bool') { $text = ConvertTo-BoolText $text }
        $problem = Test-Value $Type $text
        if (-not $problem) { $script:Value[$Key] = $text; return }
        Write-Host "  $problem"
    }
}

function V([string]$Key) { return $script:Value[$Key] }

# ----- IP helper --------------------------------------------------------------

$script:Addresses = New-Object System.Collections.ArrayList

function Get-Kind4([string]$Text) {
    $o = $Text.Split('.') | ForEach-Object { [int]$_ }
    if ($o[0] -eq 127) { return 'loopback' }
    if ($o[0] -eq 169 -and $o[1] -eq 254) { return 'link-local' }
    if ($o[0] -eq 10 -or ($o[0] -eq 172 -and $o[1] -ge 16 -and $o[1] -le 31) -or ($o[0] -eq 192 -and $o[1] -eq 168)) { return 'private' }
    if ($o[0] -eq 100 -and $o[1] -ge 64 -and $o[1] -le 127) { return 'cgnat' }
    if ($o[0] -ge 224 -or $o[0] -eq 0) { return 'reserved' }
    return 'public'
}

function Get-Kind6([string]$Text) {
    $t = $Text.ToLowerInvariant()
    if ($t -eq '::1') { return 'loopback' }
    if ($t -eq '::') { return 'reserved' }
    if ($t -match '^fe[89ab]') { return 'link-local' }
    if ($t -match '^f[cd]') { return 'ula' }
    if ($t -match '^ff') { return 'reserved' }
    if ($t -match '^[23]') { return 'global' }
    return 'reserved'
}

function Add-LocalAddress([string]$Family, [string]$Interface, [string]$Address, [string]$Note) {
    $clean = $Address
    $percent = $clean.IndexOf('%')
    if ($percent -ge 0) { $clean = $clean.Substring(0, $percent) }
    if ($Family -eq '4') {
        if (-not (Test-Ip4 $clean)) { return }
        $kind = Get-Kind4 $clean
    } else {
        if (-not (Test-Ip6 $clean)) { return }
        $kind = Get-Kind6 $clean
    }
    [void]$script:Addresses.Add([pscustomobject]@{ Family = $Family; Interface = $Interface; Address = $clean; Kind = $kind; Note = $Note })
}

function Find-LocalAddress {
    if ($env:ADCHPP_SETUP_TEST_ADDRS) {
        # Test hook: lines of "<4|6> <interface> <address> [flags]"
        foreach ($line in ($env:ADCHPP_SETUP_TEST_ADDRS -split "`r?`n")) {
            $part = $line.Trim() -split '\s+', 4
            if ($part.Count -ge 3) { Add-LocalAddress $part[0] $part[1] $part[2] $(if ($part.Count -gt 3) { $part[3] } else { '' }) }
        }
        return
    }
    foreach ($nic in [Net.NetworkInformation.NetworkInterface]::GetAllNetworkInterfaces()) {
        if ($nic.OperationalStatus -ne 'Up') { continue }
        foreach ($unicast in $nic.GetIPProperties().UnicastAddresses) {
            $family = if ($unicast.Address.AddressFamily -eq 'InterNetwork') { '4' } elseif ($unicast.Address.AddressFamily -eq 'InterNetworkV6') { '6' } else { continue }
            $notes = @()
            if ($family -eq '6' -and [string]$unicast.SuffixOrigin -eq 'Random') { $notes += 'temporary' }
            if ([string]$unicast.DuplicateAddressDetectionState -in 'Deprecated') { $notes += 'deprecated' }
            if ([string]$unicast.DuplicateAddressDetectionState -in 'Tentative', 'Duplicate') { $notes += 'tentative' }
            Add-LocalAddress $family $nic.Name $unicast.Address.IPAddressToString ($notes -join ' ')
        }
    }
}

function Get-PublicAddress([string]$Family, [string]$Url) {
    if ($Family -eq '4' -and (Test-Path Env:ADCHPP_SETUP_PUBLIC_IP4)) { return $env:ADCHPP_SETUP_PUBLIC_IP4 }
    if ($Family -eq '6' -and (Test-Path Env:ADCHPP_SETUP_PUBLIC_IP6)) { return $env:ADCHPP_SETUP_PUBLIC_IP6 }
    try {
        $client = New-Object Net.WebClient
        $text = $client.DownloadString($Url).Trim()
        if ($Family -eq '4' -and (Test-Ip4 $text)) { return $text }
        if ($Family -eq '6' -and (Test-Ip6 $text)) { return $text }
    } catch { }
    return ''
}

function Resolve-HostName([string]$Name, [string]$Family) {
    if ($env:ADCHPP_SETUP_TEST_DNS) {
        foreach ($line in ($env:ADCHPP_SETUP_TEST_DNS -split "`r?`n")) {
            $part = $line.Trim() -split '\s+'
            if ($part.Count -eq 2 -and $part[0] -eq $Name) {
                if (($Family -eq '4' -and (Test-Ip4 $part[1])) -or ($Family -eq '6' -and (Test-Ip6 $part[1]))) { $part[1] }
            }
        }
        return
    }
    try {
        $wanted = if ($Family -eq '4') { 'InterNetwork' } else { 'InterNetworkV6' }
        [Net.Dns]::GetHostAddresses($Name) | Where-Object { [string]$_.AddressFamily -eq $wanted } |
            ForEach-Object { $_.IPAddressToString }
    } catch { }
}

$script:Public4 = ''; $script:Public6 = ''
$script:Best4 = ''; $script:Best6 = ''; $script:Best4Kind = ''; $script:Best6Kind = ''
$script:HavePublic4 = $false; $script:HaveGlobal6 = $false; $script:HaveUla6 = $false
$script:HavePrivate4 = $false; $script:HaveUnstable6 = $false

function Invoke-IpHelper {
    Write-Heading 'Network analysis (IP helper)'
    Find-LocalAddress
    if ($script:Addresses.Count -eq 0) {
        Write-Host 'No local addresses were found.'
    } else {
        '{0,-8} {1,-14} {2,-40} {3,-11} {4}' -f 'Family', 'Interface', 'Address', 'Kind', 'Notes' | Write-Host
        foreach ($a in $script:Addresses) {
            '{0,-8} {1,-14} {2,-40} {3,-11} {4}' -f "IPv$($a.Family)", $a.Interface, $a.Address, $a.Kind, $a.Note | Write-Host
        }
    }

    foreach ($a in $script:Addresses) {
        if ($a.Family -eq '4') {
            if ($a.Kind -eq 'public') {
                $script:HavePublic4 = $true
                if ($script:Best4Kind -ne 'public') { $script:Best4 = $a.Address; $script:Best4Kind = 'public' }
            } elseif ($a.Kind -in 'private', 'cgnat') {
                $script:HavePrivate4 = $true
                if (-not $script:Best4) { $script:Best4 = $a.Address; $script:Best4Kind = $a.Kind }
            }
        } elseif ($a.Kind -in 'global', 'ula') {
            if ($a.Note -match 'temporary|deprecated|tentative') { $script:HaveUnstable6 = $true; continue }
            if ($a.Kind -eq 'global') {
                $script:HaveGlobal6 = $true
                if ($script:Best6Kind -ne 'global') { $script:Best6 = $a.Address; $script:Best6Kind = 'global' }
            } else {
                $script:HaveUla6 = $true
                if (-not $script:Best6) { $script:Best6 = $a.Address; $script:Best6Kind = 'ula' }
            }
        }
    }

    Ask 'ip_lookup' 'Look up your public IPv4/IPv6 addresses through an outside web service? (sends a request from this machine)' 0 'bool'
    if ((V 'ip_lookup') -eq '1') {
        $url4 = if ($env:ADCHPP_SETUP_IP4_URL) { $env:ADCHPP_SETUP_IP4_URL } else { 'https://api.ipify.org' }
        $url6 = if ($env:ADCHPP_SETUP_IP6_URL) { $env:ADCHPP_SETUP_IP6_URL } else { 'https://api6.ipify.org' }
        $script:Public4 = Get-PublicAddress '4' $url4
        $script:Public6 = Get-PublicAddress '6' $url6
        Write-Host ('Public IPv4: ' + $(if ($script:Public4) { $script:Public4 } else { 'not detected' }))
        Write-Host ('Public IPv6: ' + $(if ($script:Public6) { $script:Public6 } else { 'not detected' }))
        if ($script:Public4) {
            if (-not ($script:Addresses | Where-Object { $_.Address -eq $script:Public4 })) {
                Write-Host '  The public IPv4 address is not on this machine: it sits behind NAT. Forward the TCP port to this host on the router.'
            }
            $script:HavePublic4 = $true; $script:Best4 = $script:Public4; $script:Best4Kind = 'public'
        }
        if ($script:Public6) { $script:HaveGlobal6 = $true; $script:Best6 = $script:Public6; $script:Best6Kind = 'global' }
    }

    Write-Host ''
    if ($script:HaveUnstable6) { Write-Host 'Note: temporary (privacy) IPv6 addresses were ignored. A hub must use a stable address.' }
    $have4 = $script:HavePublic4 -or $script:HavePrivate4
    $have6 = $script:HaveGlobal6 -or $script:HaveUla6
    if ($have4 -and $have6) {
        if ($script:HavePublic4 -and $script:HaveGlobal6) {
            Write-Host 'Verdict: dual-stack with public addresses. HBRI is recommended.'
        } else {
            Write-Host 'Verdict: both address families exist, but not both publicly reachable.'
            Write-Host '         HBRI works for clients on this network (private IPv4 + unique-local IPv6), not for the internet.'
        }
        $s4 = if ($script:Best4) { $script:Best4 } else { '?' }
        $s6 = if ($script:Best6) { $script:Best6 } else { '?' }
        Write-Host "Suggested listener: BindAddress4=0.0.0.0 BindAddress6=:: HubAddress4=$s4 HubAddress6=$s6"
    } elseif ($script:Best4 -or $script:Best6) {
        Write-Host 'Verdict: only one usable address family was found. HBRI needs both IPv4 and IPv6 on the same port, so it will not be enabled.'
    } else {
        Write-Host 'Verdict: no usable address was found.'
    }
    Write-Host 'Reminder: the router must forward the hub TCP port for IPv4, and the IPv6 firewall must allow it inbound.'
    Write-Host '          Reachability from outside cannot be checked from this machine; test from another network.'
}

function Test-HubName([string]$Name, [string]$Family, [string]$Expected) {
    if ((Test-Ip4 $Name) -or (Test-Ip6 $Name)) { return }
    $record = if ($Family -eq '4') { 'A' } else { 'AAAA' }
    $found = @(Resolve-HostName $Name $Family)
    if ($found.Count -eq 0) {
        Write-Warning "$Name has no $record record (IPv$Family); HBRI would not start"
    } elseif ($Expected -and ($found -notcontains $Expected)) {
        Write-Warning "$Name resolves to $($found -join ' ') for IPv$Family, not to $Expected"
    } else {
        Write-Host "  $Name resolves for IPv${Family}: $($found -join ' ')"
    }
}

function Test-PortInUse([int]$Port) {
    $listeners = [Net.NetworkInformation.IPGlobalProperties]::GetIPGlobalProperties().GetActiveTcpListeners()
    return [bool]($listeners | Where-Object { $_.Port -eq $Port })
}

# ----- output helpers ---------------------------------------------------------

# Element text: the hub's XML reader only decodes &amp; &lt; &gt; here, so quotes stay as they are.
function ConvertTo-XmlText([string]$Text) { return $Text.Replace('&', '&amp;').Replace('<', '&lt;').Replace('>', '&gt;') }

# Attribute values additionally escape the double quote.
function ConvertTo-XmlAttribute([string]$Text) { return (ConvertTo-XmlText $Text).Replace('"', '&quot;') }

function ConvertTo-ConfigPath([string]$Path) { return $Path.Replace('\', '/') }

function Get-ConfigPath([string]$Path) {
    # Configuration paths are always written as absolute paths, so a service or another working directory works.
    return ConvertTo-ConfigPath ([IO.Path]::GetFullPath($Path))
}

function Save-Backup([string]$Path) {
    if (-not [IO.File]::Exists($Path)) { return }
    if (-not $script:BackupDirectory) {
        $script:BackupDirectory = Join-Path (V 'config_dir') ('backup-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
        [void][IO.Directory]::CreateDirectory($script:BackupDirectory)
    }
    Copy-Item -LiteralPath $Path -Destination $script:BackupDirectory -Force
}

function Write-ConfigFile([string]$Path, [string]$Content) {
    Save-Backup $Path
    $temporary = $Path + '.' + [IO.Path]::GetRandomFileName()
    try {
        [IO.File]::WriteAllText($temporary, $Content, [Text.UTF8Encoding]::new($false))
        if ([IO.File]::Exists($Path)) { [IO.File]::Replace($temporary, $Path, [NullString]::Value) } else { [IO.File]::Move($temporary, $Path) }
    } finally {
        if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
}

$NL = "`n"

# ----- main -------------------------------------------------------------------

if ($Answers) { Read-AnswersFile $Answers }

if ($IpHelper) {
    Invoke-IpHelper
    return
}

Write-Host 'ADCH++ Experimental first-time setup'
Write-Host 'Press Enter to accept the value in brackets.'

Write-Heading 'Locations'
$defaultProgram = (Get-Location).ProviderPath
foreach ($candidate in @((Get-Location).ProviderPath, $PSScriptRoot, (Split-Path -Parent $PSScriptRoot))) {
    if ($candidate -and (Test-Path -LiteralPath (Join-Path $candidate 'adchppd.exe') -PathType Leaf)) { $defaultProgram = $candidate; break }
}
Ask 'program_dir' 'Program directory (contains adchppd.exe and the plugin DLLs)' $defaultProgram 'path'
if (-not (Test-Path -LiteralPath (Join-Path (V 'program_dir') 'adchppd.exe') -PathType Leaf)) {
    Write-Warning "adchppd.exe was not found in $(V 'program_dir'); continuing anyway"
}
$script:Value['program_dir'] = [IO.Path]::GetFullPath((V 'program_dir'))
Ask 'config_dir' 'Configuration directory' (Join-Path (V 'program_dir') 'config') 'path'
Ask 'script_dir' 'Lua script directory' (Join-Path (V 'program_dir') 'Scripts') 'path'
Ask 'cert_dir' 'TLS certificate directory' (Join-Path (V 'program_dir') 'certs') 'path'
foreach ($k in 'config_dir', 'script_dir', 'cert_dir') { $script:Value[$k] = [IO.Path]::GetFullPath((V $k)) }
if (Test-Path -LiteralPath (Join-Path (V 'config_dir') 'adchpp.xml')) {
    Write-Host "A configuration already exists in $(V 'config_dir'): every file this script replaces is copied to a backup folder first."
}

Invoke-IpHelper

Write-Heading 'Hub'
Ask 'hub_name' 'Hub name' 'ADCH++' 'textreq'
Ask 'hub_description' 'Hub description' 'ADCH++ hub' 'text'
Ask 'owner' 'Owner name (shown to users, may be empty)' '' 'text'
Ask 'website' 'Website (may be empty)' '' 'text'
Ask 'network' 'Network name for hub lists (may be empty)' '' 'text'
Ask 'topic' 'Topic (overrides the description for users, may be empty)' '' 'text'

Write-Heading 'Network'
Ask 'port' 'TCP port' 2780 'int:1:65535'
if (Test-PortInUse ([int](V 'port'))) { Write-Warning "something is already listening on port $(V 'port')" }
$dualDefault = if ($script:HaveGlobal6 -or $script:HaveUla6) { 1 } else { 0 }
Ask 'ipv4_enabled' 'Listen on IPv4?' 1 'bool'
Ask 'ipv6_enabled' 'Listen on IPv6?' $dualDefault 'bool'
if ((V 'ipv4_enabled') -ne '1' -and (V 'ipv6_enabled') -ne '1') { Stop-Setup 'Enable IPv4, IPv6 or both.' }
if ((V 'ipv4_enabled') -eq '1') {
    Ask 'bind_address4' 'IPv4 address to bind (0.0.0.0 = all interfaces)' '0.0.0.0' 'ip4'
    Ask 'hub_address4' "Hub's IPv4 address or name as clients reach it (may be empty)" $script:Best4 'hostopt'
}
if ((V 'ipv6_enabled') -eq '1') {
    Ask 'bind_address6' 'IPv6 address to bind (:: = all interfaces)' '::' 'ip6'
    Ask 'hub_address6' "Hub's IPv6 address or name as clients reach it (may be empty)" $script:Best6 'hostopt'
}
if ((V 'ipv4_enabled') -eq '1' -and (V 'hub_address4')) { Test-HubName (V 'hub_address4') '4' $script:Public4 }
if ((V 'ipv6_enabled') -eq '1' -and (V 'hub_address6')) { Test-HubName (V 'hub_address6') '6' $script:Public6 }

Ask 'tls_enabled' 'Encrypt connections with TLS (adcs://)?' 1 'bool'
if ((V 'tls_enabled') -eq '1') {
    Ask 'tls_min_version' 'Minimum TLS version (2 = TLS 1.2, 3 = TLS 1.3)' 2 'int:2:3'
    Ask 'tls_generate' 'Generate a new self-signed certificate now? (needs OpenSSL)' 1 'bool'
    if ((V 'tls_generate') -eq '1') {
        $cnDefault = if ((V 'ipv4_enabled') -eq '1' -and (V 'hub_address4')) { V 'hub_address4' } elseif ((V 'ipv6_enabled') -eq '1' -and (V 'hub_address6')) { V 'hub_address6' } else { $env:COMPUTERNAME }
        Ask 'tls_common_name' 'Certificate common name (host name or IP clients use)' $cnDefault 'host'
    } else {
        Ask 'tls_certificate' 'Path of the certificate (PEM)' (Join-Path (V 'cert_dir') 'cacert.pem') 'path'
        Ask 'tls_private_key' 'Path of the private key (PEM)' (Join-Path (V 'cert_dir') 'privkey.pem') 'path'
        Ask 'tls_trusted_path' 'Trusted certificate directory' (Join-Path (V 'cert_dir') 'trusted') 'path'
    }
}

Write-Heading 'Plugins'
Ask 'plugin_script' 'Script (Lua scripts: accounts, commands, bans...)' 1 'bool'
Ask 'plugin_bloom' 'Bloom (saves upload bandwidth)' 1 'bool'
$hbriDefault = 0
if ((V 'ipv4_enabled') -eq '1' -and (V 'ipv6_enabled') -eq '1' -and $script:HavePublic4 -and $script:HaveGlobal6) { $hbriDefault = 1 }
Ask 'plugin_hbri' 'HBRI (validates dual-stack IPv4/IPv6 clients; needs IPv4 and IPv6 on the same port)' $hbriDefault 'bool'
Ask 'plugin_rtf0' 'RTF0 (rich text chat)' 1 'bool'
Ask 'plugin_bbs0' 'BBS0 (bulletin boards)' 1 'bool'

if ((V 'plugin_hbri') -eq '1') {
    if ((V 'ipv4_enabled') -ne '1' -or (V 'ipv6_enabled') -ne '1') {
        Stop-Setup 'HBRI needs IPv4 and IPv6 listeners on the same port: set ipv4_enabled=1 and ipv6_enabled=1.'
    }
    Ask 'hbri_address4' 'HBRI validation IPv4 address or name' (V 'hub_address4') 'hostopt'
    Ask 'hbri_address6' 'HBRI validation IPv6 address or name' (V 'hub_address6') 'hostopt'
    if (-not (V 'hbri_address4') -or -not (V 'hbri_address6')) { Stop-Setup 'HBRI needs both validation addresses (set hbri_address4/6 or hub_address4/6).' }
    Ask 'hbri_token_lifetime' 'Seconds a client has to answer the HBRI challenge' 20 'int:2:120'
}

if ((V 'plugin_script') -eq '1') {
    Write-Heading 'Lua scripts (access.lua is always loaded)'
    Ask 'script_bans' 'Bans' 1 'bool'
    Ask 'script_guard' 'Guard (flood and connection limits)' 1 'bool'
    Ask 'script_op' 'Operator commands' 1 'bool'
    Ask 'script_bot' 'Hub bot' 1 'bool'
    Ask 'script_history' 'Chat history' 1 'bool'
    Ask 'script_texts' 'Texts (MOTD, rules, about)' 1 'bool'
    Ask 'script_community' 'Community features (help, notices, reports)' 1 'bool'

    Write-Heading 'Hub policy'
    Ask 'max_users' 'Maximum number of unregistered users (-1 = no limit)' -1 'int:-1:1000000'
    Ask 'allow_reg' 'Let users register themselves with +mypass?' 1 'bool'
    Ask 'allow_nick_change' 'Let registered users connect with another nick?' 1 'bool'
    Ask 'op_level' 'Minimum level of operators' 3 'int:1:10000'
    Ask 'min_chat_level' 'Minimum level to chat' 0 'int:0:10000'
    Ask 'min_main_chat_level' 'Minimum level to chat in main chat' 0 'int:0:10000'
    Ask 'min_download_level' 'Minimum level to download' 0 'int:0:10000'
    Ask 'min_search_level' 'Minimum level to search' 0 'int:0:10000'
    Ask 'announce_cfg' 'Announce hub setting changes in main chat?' 1 'bool'
    Ask 'pass_in_list' 'Show passwords of lower-level users to operators in +listregs?' 0 'bool'
    Ask 'send_version' 'Show the hub version and host OS at login?' 1 'bool'
    if ((V 'script_bot') -eq '1') {
        Ask 'bot_name' 'Hub bot name (no spaces)' 'Bot' 'name'
        Ask 'bot_description' 'Hub bot description' '' 'text'
        Ask 'bot_email' 'Hub bot e-mail' '' 'text'
    }
    if ((V 'script_history') -eq '1') {
        Ask 'history_max' 'Chat messages to keep' 500 'int:0:100000'
        Ask 'history_default' 'Messages shown by +history by default' 50 'int:0:100000'
        Ask 'history_connect' 'Messages shown to users when they connect' 10 'int:0:100000'
    }
}

if ((V 'plugin_bbs0') -eq '1') {
    Write-Heading 'Bulletin boards'
    Ask 'bbs0_board_name' 'First board id (letters, digits, - and _)' 'general' 'name'
    if ((V 'bbs0_board_name') -notmatch '^[A-Za-z0-9_-]+$') { Stop-Setup 'The board id may only contain letters, digits, - and _.' }
    Ask 'bbs0_board_title' 'Board title' 'General discussion' 'textreq'
    Ask 'bbs0_board_description' 'Board description' 'Anything about this hub' 'text'
    Ask 'bbs0_board_subscribe' 'Who may read it (guest, registered, operator, superuser, owner, none)' 'guest' 'perm'
    Ask 'bbs0_board_post' 'Who may post and reply' 'registered' 'perm'
    Ask 'bbs0_max_posts' 'Maximum posts per board' 5000 'int:1:1000000'
    Ask 'bbs0_post_interval' 'Seconds a user must wait between posts' 60 'int:0:86400'
    Ask 'bbs0_max_subscriptions' 'Maximum boards a user can follow' 8 'int:1:1000'
    Ask 'bbs0_compact_every' 'Compact the index after this many changes' 256 'int:1:1000000'
}

Write-Heading 'Advanced limits'
Ask 'advanced' 'Review the connection limits and timeouts?' 0 'bool'
# Without review the limits are not asked, but an answers file may still set them.
$savedInteractive = $script:Interactive
if ((V 'advanced') -ne '1') { $script:Interactive = $false }
& {
    Ask 'max_command_size' 'Maximum command size in bytes (0 = unlimited)' 32768 'int:0:16777216'
    Ask 'buffer_size' 'Initial buffer size per user in bytes (at least 256)' 4096 'int:256:16777216'
    Ask 'max_buffer_size' 'Maximum outgoing buffer per user in bytes' 65536 'int:256:268435456'
    Ask 'overflow_timeout' 'Milliseconds before an overflowing user is disconnected' 60000 'int:1000:3600000'
    Ask 'overflow_limit' 'Percentage of users allowed to overflow before logins are refused' 25 'int:1:100'
    Ask 'disconnect_timeout' "Milliseconds to flush a user's data before disconnecting" 10000 'int:100:600000'
    Ask 'log_timeout' 'Milliseconds a login may take' 10000 'int:1000:600000'
}
$script:Interactive = $savedInteractive
if ([long](V 'max_buffer_size') -lt [long](V 'buffer_size')) { Stop-Setup 'max_buffer_size must not be smaller than buffer_size.' }

Ask 'log_enabled' 'Write a log file?' 1 'bool'
Ask 'log_file' 'Log file (strftime patterns allowed)' ((Join-Path (V 'program_dir') 'logs') + '\adchpp%Y%m.log') 'path'

if ((V 'plugin_script') -eq '1' -and (V 'script_texts') -eq '1') {
    Write-Heading 'Texts (one line each; use \n for a line break; leave empty to skip)'
    Ask 'motd' 'Message of the day' '' 'text'
    Ask 'rules' 'Rules' '' 'text'
    Ask 'about' 'About this hub' '' 'text'
}

Write-Heading 'First administrator'
Ask 'admin_create' 'Create the first administrator account?' 1 'bool'
$password = ''
if ((V 'admin_create') -eq '1') {
    if ((V 'plugin_script') -ne '1') { Stop-Setup 'Accounts are handled by the Script plugin: enable plugin_script or skip the administrator.' }
    Ask 'admin_nick' 'Administrator nickname' 'admin' 'name'
    Ask 'admin_level' 'Administrator level' 10 'int:1:10000'
    if ($env:ADCHPP_ADMIN_PASSWORD) { $password = $env:ADCHPP_ADMIN_PASSWORD }
    elseif ($script:Given.ContainsKey('admin_password')) { $password = $script:Given['admin_password'] }
    if (-not $password) {
        if (-not $script:Interactive) { Stop-Setup 'Give the administrator password through ADCHPP_ADMIN_PASSWORD or admin_password.' }
        while ($true) {
            $first = Read-Host 'Administrator password' -AsSecureString
            $second = Read-Host 'Repeat the password' -AsSecureString
            $a = [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR($first))
            $b = [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR($second))
            if ($a -and $a -ceq $b) { $password = $a; break }
            Write-Host '  Empty or different, try again.'
        }
    }
    if (Test-HasControl $password) { Stop-Setup 'The password must not contain control characters.' }
    if (-not $password) { Stop-Setup 'The administrator password is empty.' }
}

Write-Heading 'Extras'
Ask 'open_firewall' 'Add a Windows Firewall rule for the hub port? (needs an elevated prompt)' 0 'bool'
Ask 'install_service' 'Install ADCH++ as a Windows service? (needs an elevated prompt)' 0 'bool'

Write-Heading 'Summary'
Write-Host "Configuration:   $(V 'config_dir')"
Write-Host "Hub:             $(V 'hub_name') on port $(V 'port') (IPv4: $(V 'ipv4_enabled'), IPv6: $(V 'ipv6_enabled'), TLS: $(V 'tls_enabled'))"
$plugins = @('script', 'bloom', 'hbri', 'rtf0', 'bbs0' | Where-Object { (V "plugin_$_") -eq '1' })
Write-Host "Plugins:         $(if ($plugins) { $plugins -join ' ' } else { 'none' })"
if ((V 'plugin_hbri') -eq '1') { Write-Host "HBRI addresses:  $(V 'hbri_address4') / $(V 'hbri_address6'), token lifetime $(V 'hbri_token_lifetime') s" }
if ($script:Interactive) {
    Ask 'confirm_write' 'Write these files now?' 1 'bool'
    if ((V 'confirm_write') -ne '1') { Write-Host 'Nothing was written.'; return }
}

# ----- write ------------------------------------------------------------------

Write-Heading 'Writing'
$configDir = V 'config_dir'
try {
    [void][IO.Directory]::CreateDirectory($configDir)
    $probe = Join-Path $configDir ('.write-test-' + [IO.Path]::GetRandomFileName())
    [IO.File]::WriteAllText($probe, 'x'); [IO.File]::Delete($probe)
} catch {
    Stop-Setup "Cannot write to ${configDir}: $($_.Exception.Message)`nIf ADCH++ is installed under Program Files, run Setup.cmd with 'Run as administrator'."
}
$logDirectory = Split-Path -Parent (V 'log_file')
if ($logDirectory) { [void][IO.Directory]::CreateDirectory($logDirectory) }

$certPath = ''; $keyPath = ''; $trustedPath = ''
if ((V 'tls_enabled') -eq '1') {
    if ((V 'tls_generate') -eq '1') {
        $generator = Join-Path $PSScriptRoot 'Generate_certs.ps1'
        if (-not (Test-Path -LiteralPath $generator)) { $generator = Join-Path (V 'program_dir') 'Generate_certs.ps1' }
        if (-not (Test-Path -LiteralPath $generator)) { Stop-Setup 'Generate_certs.ps1 was not found next to this script.' }
        $certDir = V 'cert_dir'
        foreach ($name in 'cacert.pem', 'privkey.pem', 'dhparam.pem') {
            $existing = Join-Path $certDir $name
            if ([IO.File]::Exists($existing)) {
                if ($script:Interactive -and -not $Force) { Stop-Setup "$existing already exists; remove it or use -Force." }
                Save-Backup $existing
            }
        }
        $dns = New-Object System.Collections.ArrayList
        $ips = New-Object System.Collections.ArrayList
        foreach ($name in @((V 'hub_address4'), (V 'hub_address6'))) {
            if (-not $name) { continue }
            if ((Test-Ip4 $name) -or (Test-Ip6 $name)) { if ($ips -notcontains $name) { [void]$ips.Add($name) } }
            elseif ($dns -notcontains $name) { [void]$dns.Add($name) }
        }
        try {
            & $generator -OutputDirectory $certDir -CommonName (V 'tls_common_name') -DnsName $dns.ToArray() -IpAddress $ips.ToArray() -Force
        } catch {
            Stop-Setup ("Could not create the certificate: $($_.Exception.Message)`nInstall OpenSSL, or use tls_generate=0 with your own certificate, or tls_enabled=0.")
        }
        $certPath = Join-Path $certDir 'cacert.pem'; $keyPath = Join-Path $certDir 'privkey.pem'
        $trustedPath = (Join-Path $certDir 'trusted') + '\'
    } else {
        $certPath = V 'tls_certificate'; $keyPath = V 'tls_private_key'; $trustedPath = V 'tls_trusted_path'
        if (-not (Test-Path -LiteralPath $certPath)) { Write-Warning "certificate not readable yet: $certPath" }
        if (-not (Test-Path -LiteralPath $keyPath)) { Write-Warning "private key not readable yet: $keyPath" }
    }
}

$server = '<Server Port="' + (V 'port') + '"'
if ((V 'ipv4_enabled') -eq '1') { $server += ' BindAddress4="' + (ConvertTo-XmlAttribute (V 'bind_address4')) + '"' }
if ((V 'ipv6_enabled') -eq '1') { $server += ' BindAddress6="' + (ConvertTo-XmlAttribute (V 'bind_address6')) + '"' }
if ((V 'ipv4_enabled') -eq '1' -and (V 'hub_address4')) { $server += ' HubAddress4="' + (ConvertTo-XmlAttribute (V 'hub_address4')) + '"' }
if ((V 'ipv6_enabled') -eq '1' -and (V 'hub_address6')) { $server += ' HubAddress6="' + (ConvertTo-XmlAttribute (V 'hub_address6')) + '"' }
if ((V 'tls_enabled') -eq '1') {
    $server += ' TLS="1" Certificate="' + (ConvertTo-XmlAttribute (Get-ConfigPath $certPath)) + '" PrivateKey="' + (ConvertTo-XmlAttribute (Get-ConfigPath $keyPath)) + '"'
    $server += ' TrustedPath="' + (ConvertTo-XmlAttribute ((Get-ConfigPath $trustedPath).TrimEnd('/') + '/')) + '"'
    if ((V 'tls_generate') -eq '1') { $server += ' DHParams="' + (ConvertTo-XmlAttribute (Get-ConfigPath (Join-Path (V 'cert_dir') 'dhparam.pem'))) + '"' }
    $server += ' MinVersion="' + (V 'tls_min_version') + '" SecurityLevel="2"'
}
$server += '/>'

$pluginLines = ''
foreach ($pair in @(@('script', 'Script'), @('bloom', 'Bloom'), @('hbri', 'HBRI'), @('rtf0', 'RTF0'), @('bbs0', 'BBS0'))) {
    if ((V "plugin_$($pair[0])") -eq '1') { $pluginLines += "`t`t<Plugin>$($pair[1])</Plugin>$NL" }
}

$programPath = (Get-ConfigPath (V 'program_dir')).TrimEnd('/') + '/'
$adchpp = @"
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<!-- Written by Setup.ps1. See etc/adchpp.xml in the source tree for every option. -->
<ADCHubPlusPlus>
	<Settings>
		<HubName type="string">$(ConvertTo-XmlText (V 'hub_name'))</HubName>
		<Description type="string">$(ConvertTo-XmlText (V 'hub_description'))</Description>
		<Log type="int">$(V 'log_enabled')</Log>
		<LogFile type="string">$(ConvertTo-XmlText (Get-ConfigPath (V 'log_file')))</LogFile>
		<MaxCommandSize type="int">$(V 'max_command_size')</MaxCommandSize>
		<BufferSize type="int">$(V 'buffer_size')</BufferSize>
		<MaxBufferSize type="int">$(V 'max_buffer_size')</MaxBufferSize>
		<OverflowTimeout type="int">$(V 'overflow_timeout')</OverflowTimeout>
		<OverflowLimit type="unsignedByte">$(V 'overflow_limit')</OverflowLimit>
		<DisconnectTimeout type="int">$(V 'disconnect_timeout')</DisconnectTimeout>
		<LogTimeout type="int">$(V 'log_timeout')</LogTimeout>
	</Settings>

	<Servers>
		$server
	</Servers>

	<Plugins Path="$(ConvertTo-XmlAttribute $programPath)">
$pluginLines	</Plugins>
</ADCHubPlusPlus>

"@
Write-ConfigFile (Join-Path $configDir 'adchpp.xml') ($adchpp -replace "`r`n", $NL)

if ((V 'plugin_script') -eq '1') {
    $scripts = "`t`t<Script>access.lua</Script>$NL"
    foreach ($pair in @(@('bans', 'access.bans.lua'), @('guard', 'access.guard.lua'), @('op', 'access.op.lua'), @('bot', 'access.bot.lua'),
            @('history', 'history.lua'), @('texts', 'texts.lua'), @('community', 'community.lua'))) {
        if ((V "script_$($pair[0])") -eq '1') { $scripts += "`t`t<Script>$($pair[1])</Script>$NL" }
    }
    $scriptPath = (Get-ConfigPath (V 'script_dir')).TrimEnd('/') + '/'
    $scriptXml = @"
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<!--Ensure that you load the scripts in this order so that they work correctly.-->
<ScriptPlugin>
	<Engine language="lua" scriptPath="$(ConvertTo-XmlAttribute $scriptPath)">
$scripts	</Engine>
</ScriptPlugin>

"@
    Write-ConfigFile (Join-Path $configDir 'Script.xml') ($scriptXml -replace "`r`n", $NL)
    if (-not (Test-Path -LiteralPath (V 'script_dir'))) {
        Write-Warning "the script directory does not exist yet: $(V 'script_dir') (copy plugins\Script\examples there)"
    }
}

if ((V 'plugin_hbri') -eq '1') {
    $hbri = @"
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<HBRI>
	<Settings Enabled="1" Address4="$(ConvertTo-XmlAttribute (V 'hbri_address4'))" Address6="$(ConvertTo-XmlAttribute (V 'hbri_address6'))" Port="$(V 'port')" TokenLifetime="$(V 'hbri_token_lifetime')"/>
</HBRI>

"@
    Write-ConfigFile (Join-Path $configDir 'HBRI.xml') ($hbri -replace "`r`n", $NL)
}

if ((V 'plugin_rtf0') -eq '1') {
    $rtf0 = @"
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<RTF0>
	<Enabled>1</Enabled>
</RTF0>

"@
    Write-ConfigFile (Join-Path $configDir 'RTF0.xml') ($rtf0 -replace "`r`n", $NL)
}

if ((V 'plugin_bbs0') -eq '1') {
    $bbs0 = @"
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<BBS0>
	<Settings Enabled="1" IndexFile="BBS0.index" MaxPostsPerBoard="$(V 'bbs0_max_posts')" PostInterval="$(V 'bbs0_post_interval')" MaxSubscriptions="$(V 'bbs0_max_subscriptions')" CompactEvery="$(V 'bbs0_compact_every')"/>
	<Boards>
		<Board Name="$(ConvertTo-XmlAttribute (V 'bbs0_board_name'))"
			Title="$(ConvertTo-XmlAttribute (V 'bbs0_board_title'))"
			Description="$(ConvertTo-XmlAttribute (V 'bbs0_board_description'))"
			MaxSize="262144"
			ReplayDays="90"
			Subscribe="$(V 'bbs0_board_subscribe')"
			Post="$(V 'bbs0_board_post')"
			Reply="$(V 'bbs0_board_post')"
			WithdrawOwn="registered"
			WithdrawAny="operator"/>
	</Boards>
</BBS0>

"@
    Write-ConfigFile (Join-Path $configDir 'BBS0.xml') ($bbs0 -replace "`r`n", $NL)
}

if ((V 'plugin_script') -eq '1') {
    $settings = [ordered]@{
        owner = (V 'owner'); website = (V 'website'); network = (V 'network'); topic = (V 'topic')
        maxusers = [int](V 'max_users'); allowreg = [int](V 'allow_reg'); allownickchange = [int](V 'allow_nick_change')
        oplevel = [int](V 'op_level'); minchatlevel = [int](V 'min_chat_level'); minmainchatlevel = [int](V 'min_main_chat_level')
        mindownloadlevel = [int](V 'min_download_level'); minsearchlevel = [int](V 'min_search_level')
        announcecfg = [int](V 'announce_cfg'); passinlist = [int](V 'pass_in_list'); sendversion = [int](V 'send_version')
    }
    $scheme = if ((V 'tls_enabled') -eq '1') { 'adcs' } else { 'adc' }
    $address = if ((V 'ipv4_enabled') -eq '1' -and (V 'hub_address4')) { V 'hub_address4' } elseif ((V 'ipv6_enabled') -eq '1' -and (V 'hub_address6')) { V 'hub_address6' } else { '' }
    if ($address) {
        if ($address.Contains(':')) { $address = "[$address]" }
        $settings['address'] = "${scheme}://${address}:$(V 'port')"
    }
    if ((V 'script_bot') -eq '1') {
        $settings['botname'] = (V 'bot_name'); $settings['botdescription'] = (V 'bot_description'); $settings['botemail'] = (V 'bot_email')
    }
    if ((V 'script_history') -eq '1') {
        $settings['history_max'] = [int](V 'history_max'); $settings['history_default'] = [int](V 'history_default'); $settings['history_connect'] = [int](V 'history_connect')
    }
    Write-ConfigFile (Join-Path $configDir 'settings.txt') ((ConvertTo-Json -InputObject $settings -Compress) + $NL)

    if ((V 'script_texts') -eq '1') {
        foreach ($text in 'motd', 'rules', 'about') {
            if (-not (V $text)) { continue }
            $content = (V $text).Replace('\n', $NL)
            Write-ConfigFile (Join-Path $configDir "$text.txt") ($content + $NL)
        }
    }
}

if ((V 'admin_create') -eq '1') {
    $users = Join-Path $configDir 'users.txt'
    if ([IO.File]::Exists($users) -and (Get-Item -LiteralPath $users).Length -gt 0 -and -not $Force) {
        Write-Warning "$users already has accounts; the administrator was not added (use -Force to replace them, or +regnick in the hub)"
    } else {
        $account = [ordered]@{
            nick = (V 'admin_nick'); password = $password; level = [int](V 'admin_level')
            regby = (V 'admin_nick'); regtime = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
        }
        Write-ConfigFile $users ((ConvertTo-Json -InputObject @($account) -Compress) + $NL)
        Write-Host "Administrator '$(V 'admin_nick')' saved (level $(V 'admin_level'))."
    }
}

$elevated = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

if ((V 'open_firewall') -eq '1') {
    if (-not $elevated) {
        Write-Warning 'The firewall rule was skipped: run this script from an elevated prompt, or run:'
        Write-Host "  New-NetFirewallRule -DisplayName 'ADCH++ Experimental' -Direction Inbound -Protocol TCP -LocalPort $(V 'port') -Action Allow"
    } else {
        New-NetFirewallRule -DisplayName "ADCH++ Experimental (TCP $(V 'port'))" -Direction Inbound -Protocol TCP -LocalPort ([int](V 'port')) -Action Allow | Out-Null
        Write-Host "Firewall rule added for TCP $(V 'port')."
    }
}
if ((V 'ipv4_enabled') -eq '1') { Write-Host "Router: forward TCP $(V 'port') to this machine for IPv4." }
if ((V 'ipv6_enabled') -eq '1') { Write-Host "IPv6:   allow TCP $(V 'port') to this machine in the router's IPv6 firewall." }

if ((V 'install_service') -eq '1') {
    $exe = Join-Path (V 'program_dir') 'adchppd.exe'
    if (-not $elevated) {
        Write-Warning 'The service was not installed: run this script from an elevated prompt, or run:'
        Write-Host "  & '$exe' -c '$(V 'config_dir')' -i adchppd-experimental"
    } elseif (-not (Test-Path -LiteralPath $exe)) {
        Write-Warning "Cannot install the service: $exe does not exist."
    } else {
        & $exe -c (V 'config_dir') -i adchppd-experimental
        Write-Host 'Service adchppd-experimental installed. Start it with: Start-Service adchppd-experimental'
    }
}

Write-Heading 'Done'
if ($script:BackupDirectory) { Write-Host "Replaced files were backed up in $script:BackupDirectory" }
Write-Host 'Start the hub with:'
Write-Host "  cd '$(V 'program_dir')'; .\adchppd.exe -c '$(V 'config_dir')'"
