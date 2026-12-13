#!/usr/bin/env bash
# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.
#
# First-time setup for ADCH++ Experimental: asks for every option, writes the
# configuration files, and includes an IP helper for IPv4/IPv6 and HBRI.
#
#   linux/setup.sh                       interactive setup
#   linux/setup.sh --answers hub.conf    take answers from a file (key=value)
#   linux/setup.sh --non-interactive     use answers and defaults, never prompt
#   linux/setup.sh --ip-helper           only analyze the network and exit
#
# The KEYS list below contains the supported answer names.

set -u
# The setup files, logs, key material and rollback copies are private hub data.
umask 077
# Bash 5.2 treats '&' in a replacement string as the matched text; escaping needs it literal.
shopt -u patsub_replacement 2>/dev/null || true

SELF_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

# ----- answer keys ---------------------------------------------------------

KEYS=" program_dir config_dir script_dir cert_dir \
hub_name hub_description log_enabled log_file \
port ipv4_enabled ipv6_enabled bind_address4 bind_address6 hub_address4 hub_address6 \
tls_enabled tls_generate tls_common_name tls_certificate tls_private_key tls_trusted_path tls_min_version \
plugin_script plugin_bloom plugin_hbri plugin_rtf0 plugin_bbs0 \
script_bans script_guard script_op script_bot script_history script_texts script_community \
hbri_address4 hbri_address6 hbri_token_lifetime \
bbs0_max_posts bbs0_post_interval bbs0_max_subscriptions bbs0_compact_every \
bbs0_board_name bbs0_board_title bbs0_board_description bbs0_board_subscribe bbs0_board_post \
owner website network topic max_users allow_reg allow_nick_change op_level \
min_chat_level min_download_level min_main_chat_level min_search_level \
announce_cfg pass_in_list send_version bot_name bot_description bot_email \
history_max history_default history_connect \
advanced max_command_size buffer_size max_buffer_size overflow_timeout overflow_limit \
disconnect_timeout log_timeout \
motd rules about \
admin_create admin_nick admin_level admin_password \
ip_lookup install_service open_firewall "

declare -A ANSWER=()    # from the answers file
declare -A VALUE=()     # resolved values
INTERACTIVE=1
ANSWERS_FILE=""
IP_HELPER_ONLY=0
FORCE=0

die() { printf 'Error: %s\n' "$*" >&2; exit 1; }
warn() { printf 'Warning: %s\n' "$*" >&2; }
say() { printf '%s\n' "$*"; }
heading() { printf '\n== %s ==\n' "$*"; }

usage() {
    sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    cat <<'EOF'

Options:
  --answers FILE      read key=value answers, one per line
  --non-interactive   never prompt; use answers, then defaults
  --ip-helper         only analyze the network (no files are written)
  --force             replace existing configuration without asking (a backup is still made)
  -h, --help          show this help
EOF
}

# ----- answers file --------------------------------------------------------

load_answers() {
    local file=$1 line key value number=0
    [ -r "$file" ] || die "cannot read answers file: $file"
    while IFS= read -r line || [ -n "$line" ]; do
        number=$((number + 1))
        line=${line%$'\r'}
        # strip leading whitespace
        line=${line#"${line%%[![:space:]]*}"}
        case $line in ''|'#'*) continue ;; esac
        case $line in *=*) ;; *) die "$file:$number: expected key=value" ;; esac
        key=${line%%=*}
        value=${line#*=}
        key=${key%"${key##*[![:space:]]}"}
        value=${value#"${value%%[![:space:]]*}"}
        value=${value%"${value##*[![:space:]]}"}
        case $KEYS in *" $key "*) ;; *) die "$file:$number: unknown answer key '$key'" ;; esac
        ANSWER[$key]=$value
    done < "$file"
}

# ----- validation ----------------------------------------------------------

has_control() { [[ $1 =~ [[:cntrl:]] ]]; }

valid_ip4() {
    local ip=$1 part
    [[ $ip =~ ^[0-9]{1,3}(\.[0-9]{1,3}){3}$ ]] || return 1
    local IFS=.
    for part in $ip; do [ $((10#$part)) -le 255 ] || return 1; done
}

valid_ip6() {
    local ip=$1 head tail group count=0 compressed=0 parts
    [[ $ip == *:* ]] || return 1
    [[ $ip =~ ^[0-9A-Fa-f:.]+$ ]] || return 1
    [[ $ip != *:::* ]] || return 1
    if [[ $ip == *::* ]]; then
        compressed=1
        [[ ${ip#*::} != *::* ]] || return 1
        head=${ip%%::*}; tail=${ip#*::}
    else
        head=$ip; tail=""
    fi
    local IFS=:
    for group in $head $tail; do
        if [[ $group == *.* ]]; then
            # an embedded IPv4 address is only allowed as the last group and counts as two
            valid_ip4 "$group" || return 1
            count=$((count + 2))
        else
            [[ $group =~ ^[0-9A-Fa-f]{1,4}$ ]] || return 1
            count=$((count + 1))
        fi
    done
    [[ $ip != :* || $ip == ::* ]] || return 1
    [[ $ip != *: || $ip == *:: ]] || return 1
    if [ $compressed -eq 1 ]; then [ $count -le 7 ]; else [ $count -eq 8 ]; fi
}

valid_host() {
    local host=$1
    [ -n "$host" ] && [ ${#host} -le 253 ] || return 1
    valid_ip4 "$host" && return 0
    valid_ip6 "$host" && return 0
    [[ $host =~ ^[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$ ]]
}

ERR=""
# check TYPE VALUE -> 0 when valid; sets ERR otherwise.
check() {
    local type=$1 value=$2
    ERR=""
    case $type in
        bool) [[ $value =~ ^[01]$ ]] || { ERR="enter 1 or 0 (or y/n)"; return 1; } ;;
        text) has_control "$value" && { ERR="control characters are not allowed"; return 1; } ;;
        textreq) { [ -n "$value" ] && ! has_control "$value"; } || { ERR="enter some text without control characters"; return 1; } ;;
        name) { [ -n "$value" ] && [[ $value != *[[:space:]]* ]] && ! has_control "$value"; } \
                || { ERR="enter a name without whitespace or control characters"; return 1; } ;;
        host) valid_host "$value" || { ERR="enter an IP address or a host name"; return 1; } ;;
        hostopt) { [ -z "$value" ] || valid_host "$value"; } || { ERR="enter an IP address or host name, or leave empty"; return 1; } ;;
        ip4) valid_ip4 "$value" || { ERR="enter an IPv4 address such as 192.0.2.10"; return 1; } ;;
        ip6) valid_ip6 "$value" || { ERR="enter an IPv6 address such as 2001:db8::10"; return 1; } ;;
        path) { [ -n "$value" ] && ! has_control "$value"; } || { ERR="enter a path"; return 1; } ;;
        perm) case $value in guest|registered|operator|superuser|owner|none) ;; *) ERR="use guest, registered, operator, superuser, owner or none"; return 1 ;; esac ;;
        int:*)
            local range=${type#int:} min max
            min=${range%%:*}; max=${range#*:}
            [[ $value =~ ^-?[0-9]{1,15}$ ]] || { ERR="enter a whole number from $min to $max"; return 1; }
            { [ "$value" -ge "$min" ] && [ "$value" -le "$max" ]; } || { ERR="enter a whole number from $min to $max"; return 1; } ;;
        *) die "internal error: unknown type $type" ;;
    esac
    return 0
}

# ----- prompting -----------------------------------------------------------

normalize_bool() {
    case ${1,,} in y|yes|true|1|on) printf 1 ;; n|no|false|0|off) printf 0 ;; *) printf '%s' "$1" ;; esac
}

# ask KEY "Prompt" DEFAULT TYPE
ask() {
    local key=$1 prompt=$2 default=$3 type=$4 value shown
    if [ -n "${ANSWER[$key]+x}" ]; then
        value=${ANSWER[$key]}
        [ "$type" = bool ] && value=$(normalize_bool "$value")
        check "$type" "$value" || die "answer '$key': $ERR"
        VALUE[$key]=$value
        return
    fi
    if [ "$INTERACTIVE" -eq 0 ]; then
        value=$default
        check "$type" "$value" || die "default for '$key' is not valid: $ERR"
        VALUE[$key]=$value
        return
    fi
    shown=$default
    [ "$type" = bool ] && { [ "$default" = 1 ] && shown=Y/n || shown=y/N; }
    while :; do
        printf '%s [%s]: ' "$prompt" "$shown" >&2
        IFS= read -r value || die "input ended; use --answers for unattended runs"
        value=${value%$'\r'}
        [ -z "$value" ] && value=$default
        [ "$type" = bool ] && value=$(normalize_bool "$value")
        if check "$type" "$value"; then VALUE[$key]=$value; return; fi
        printf '  %s\n' "$ERR" >&2
    done
}

# ----- address discovery (IP helper) --------------------------------------

declare -a ADDR_FAMILY=() ADDR_IF=() ADDR_IP=() ADDR_KIND=() ADDR_NOTE=()

classify4() {
    local IFS=. a b c d
    read -r a b c d <<<"$1"
    a=$((10#$a)); b=$((10#$b))
    if [ "$a" -eq 127 ]; then echo loopback
    elif [ "$a" -eq 169 ] && [ "$b" -eq 254 ]; then echo link-local
    elif [ "$a" -eq 10 ] || { [ "$a" -eq 172 ] && [ "$b" -ge 16 ] && [ "$b" -le 31 ]; } || { [ "$a" -eq 192 ] && [ "$b" -eq 168 ]; }; then echo private
    elif [ "$a" -eq 100 ] && [ "$b" -ge 64 ] && [ "$b" -le 127 ]; then echo cgnat
    elif [ "$a" -ge 224 ]; then echo reserved
    elif [ "$a" -eq 0 ]; then echo reserved
    else echo public; fi
}

classify6() {
    local ip=${1,,}
    case $ip in
        ::1) echo loopback ;;
        ::) echo reserved ;;
        fe8*|fe9*|fea*|feb*) echo link-local ;;
        fc*|fd*) echo ula ;;
        ff*) echo reserved ;;
        2*|3*) echo global ;;
        *) echo reserved ;;
    esac
}

discover_addresses() {
    local line family iface ip rest kind note
    if [ -n "${ADCHPP_SETUP_TEST_ADDRS:-}" ]; then
        # Test hook: lines of "<4|6> <interface> <address> [flags]"
        local lines=$ADCHPP_SETUP_TEST_ADDRS
    elif command -v ip >/dev/null 2>&1; then
        local lines=""
        while IFS= read -r line; do
            # 2: eth0    inet 192.168.1.5/24 brd ... scope global dynamic eth0
            set -- $line
            iface=$2; family=$3; ip=${4%%/*}
            rest=" $* "
            case $family in inet) family=4 ;; inet6) family=6 ;; *) continue ;; esac
            note=""
            [[ $rest == *" temporary "* ]] && note="$note temporary"
            [[ $rest == *" deprecated "* ]] && note="$note deprecated"
            [[ $rest == *" tentative "* ]] && note="$note tentative"
            lines+="$family $iface $ip$note"$'\n'
        done < <(ip -o addr show 2>/dev/null)
    else
        warn "the 'ip' command is not available, so local addresses cannot be listed"
        return
    fi
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        set -- $line
        family=$1; iface=$2; ip=$3; shift 3
        note="$*"
        if [ "$family" = 4 ]; then valid_ip4 "$ip" || continue; kind=$(classify4 "$ip")
        else valid_ip6 "$ip" || continue; kind=$(classify6 "$ip"); fi
        ADDR_FAMILY+=("$family"); ADDR_IF+=("$iface"); ADDR_IP+=("$ip")
        ADDR_KIND+=("$kind"); ADDR_NOTE+=("$note")
    done <<<"$lines"
}

fetch_public() {
    local family=$1 url=$2 body=""
    if [ "$family" = 4 ] && [ -n "${ADCHPP_SETUP_PUBLIC_IP4+x}" ]; then printf '%s' "$ADCHPP_SETUP_PUBLIC_IP4"; return; fi
    if [ "$family" = 6 ] && [ -n "${ADCHPP_SETUP_PUBLIC_IP6+x}" ]; then printf '%s' "$ADCHPP_SETUP_PUBLIC_IP6"; return; fi
    if command -v curl >/dev/null 2>&1; then
        body=$(curl -fsS -m 6 "-$family" "$url" 2>/dev/null)
    elif command -v wget >/dev/null 2>&1; then
        body=$(wget -q -T 6 -O - "-$family" "$url" 2>/dev/null)
    fi
    body=${body//[[:space:]]/}
    if [ "$family" = 4 ] && valid_ip4 "$body"; then printf '%s' "$body"
    elif [ "$family" = 6 ] && valid_ip6 "$body"; then printf '%s' "$body"; fi
}

resolve_host() {  # resolve_host NAME FAMILY -> addresses, one per line
    local name=$1 family=$2
    if [ -n "${ADCHPP_SETUP_TEST_DNS:-}" ]; then
        # Test hook: lines of "<name> <address>"
        while read -r n a; do [ "$n" = "$name" ] && printf '%s\n' "$a"; done <<<"$ADCHPP_SETUP_TEST_DNS" | while read -r a; do
            if [ "$family" = 4 ] && valid_ip4 "$a"; then echo "$a"; fi
            if [ "$family" = 6 ] && valid_ip6 "$a"; then echo "$a"; fi
        done
        return
    fi
    command -v getent >/dev/null 2>&1 || return
    getent "ahostsv$family" "$name" 2>/dev/null | awk '{print $1}' | sort -u
}

PUBLIC4=""; PUBLIC6=""
BEST4=""; BEST6=""; BEST4_KIND=""; BEST6_KIND=""
HAVE_PUBLIC4=0; HAVE_GLOBAL6=0; HAVE_ULA6=0; HAVE_PRIVATE4=0; HAVE_UNSTABLE6=0

ip_helper() {
    local i kind note first4="" first6=""
    heading "Network analysis (IP helper)"
    discover_addresses

    if [ ${#ADDR_IP[@]} -eq 0 ]; then
        say "No local addresses were found."
    else
        printf '%-8s %-6s %-40s %-11s %s\n' Family Iface Address Kind Notes
        for i in "${!ADDR_IP[@]}"; do
            printf '%-8s %-6s %-40s %-11s %s\n' "IPv${ADDR_FAMILY[$i]}" "${ADDR_IF[$i]}" "${ADDR_IP[$i]}" "${ADDR_KIND[$i]}" "${ADDR_NOTE[$i]# }"
        done
    fi

    for i in "${!ADDR_IP[@]}"; do
        kind=${ADDR_KIND[$i]}; note=${ADDR_NOTE[$i]}
        if [ "${ADDR_FAMILY[$i]}" = 4 ]; then
            case $kind in
                public) HAVE_PUBLIC4=1; [ "$BEST4_KIND" = public ] || { BEST4=${ADDR_IP[$i]}; BEST4_KIND=public; } ;;
                private|cgnat) HAVE_PRIVATE4=1; [ -n "$BEST4" ] || { BEST4=${ADDR_IP[$i]}; BEST4_KIND=$kind; } ;;
            esac
        else
            case $kind in
                global|ula)
                    if [[ $note == *temporary* || $note == *deprecated* || $note == *tentative* ]]; then HAVE_UNSTABLE6=1; continue; fi
                    if [ "$kind" = global ]; then HAVE_GLOBAL6=1; [ "$BEST6_KIND" = global ] || { BEST6=${ADDR_IP[$i]}; BEST6_KIND=global; }
                    else HAVE_ULA6=1; [ -n "$BEST6" ] || { BEST6=${ADDR_IP[$i]}; BEST6_KIND=ula; }; fi ;;
            esac
        fi
    done

    ask ip_lookup "Look up your public IPv4/IPv6 addresses through an outside web service? (sends a request from this machine)" 0 bool
    if [ "${VALUE[ip_lookup]}" = 1 ]; then
        PUBLIC4=$(fetch_public 4 "${ADCHPP_SETUP_IP4_URL:-https://api.ipify.org}")
        PUBLIC6=$(fetch_public 6 "${ADCHPP_SETUP_IP6_URL:-https://api6.ipify.org}")
        say "Public IPv4: ${PUBLIC4:-not detected}"
        say "Public IPv6: ${PUBLIC6:-not detected}"
        if [ -n "$PUBLIC4" ]; then
            local local4=0
            for i in "${!ADDR_IP[@]}"; do [ "${ADDR_IP[$i]}" = "$PUBLIC4" ] && local4=1; done
            if [ $local4 -eq 0 ]; then
                say "  The public IPv4 address is not on this machine: it sits behind NAT. Forward TCP port to this host on the router."
            fi
            HAVE_PUBLIC4=1; BEST4=$PUBLIC4; BEST4_KIND=public
        fi
        if [ -n "$PUBLIC6" ]; then
            HAVE_GLOBAL6=1; BEST6=$PUBLIC6; BEST6_KIND=global
        fi
    fi

    say
    if [ $HAVE_UNSTABLE6 -eq 1 ]; then
        say "Note: temporary (privacy) IPv6 addresses were ignored. A hub must use a stable address."
    fi
    if { [ $HAVE_PUBLIC4 -eq 1 ] || [ $HAVE_PRIVATE4 -eq 1 ]; } && { [ $HAVE_GLOBAL6 -eq 1 ] || [ $HAVE_ULA6 -eq 1 ]; }; then
        if [ $HAVE_PUBLIC4 -eq 1 ] && [ $HAVE_GLOBAL6 -eq 1 ]; then
            say "Verdict: dual-stack with public addresses. HBRI is recommended."
        else
            say "Verdict: both address families exist, but not both publicly reachable."
            say "         HBRI works for clients on this network (private IPv4 + unique-local IPv6), not for the internet."
        fi
        say "Suggested listener: BindAddress4=0.0.0.0 BindAddress6=:: HubAddress4=${BEST4:-?} HubAddress6=${BEST6:-?}"
    elif [ -n "$BEST4$BEST6" ]; then
        say "Verdict: only one usable address family was found. HBRI needs both IPv4 and IPv6 on the same port, so it will not be enabled."
    else
        say "Verdict: no usable address was found."
    fi
    say "Reminder: the router must forward the hub TCP port for IPv4, and the IPv6 firewall must allow it inbound."
    say "          Reachability from outside cannot be checked from this machine; test from another network."
}

dns_check() {
    local name=$1 family=$2 expected=$3 found a ok=0 record=A
    [ "$family" = 6 ] && record=AAAA
    valid_ip4 "$name" && return; valid_ip6 "$name" && return
    found=$(resolve_host "$name" "$family")
    if [ -z "$found" ]; then
        warn "$name has no $record record (IPv$family); HBRI would not start"
        return
    fi
    while read -r a; do [ "$a" = "$expected" ] && ok=1; done <<<"$found"
    if [ -n "$expected" ] && [ $ok -eq 0 ]; then
        warn "$name resolves to $(echo $found) for IPv$family, not to $expected"
    else
        say "  $name resolves for IPv$family: $(echo $found)"
    fi
}

port_in_use() {
    local port=$1 host
    for host in 127.0.0.1 ::1; do
        if (exec 3<>"/dev/tcp/$host/$port") 2>/dev/null; then return 0; fi
    done
    return 1
}

# ----- output helpers ------------------------------------------------------

xml_text() {  # element text: the hub's XML reader only decodes &amp; &lt; &gt; here
    local s=$1
    s=${s//&/&amp;}; s=${s//</&lt;}; s=${s//>/&gt;}
    printf '%s' "$s"
}

xml_escape() {  # attribute values
    local s
    s=$(xml_text "$1")
    s=${s//\"/&quot;}
    printf '%s' "$s"
}

json_escape() {
    local s=$1
    s=${s//\\/\\\\}; s=${s//\"/\\\"}
    printf '%s' "$s"
}

json_value() {  # numbers stay numbers when they are plain integers
    if [[ $1 =~ ^-?[0-9]{1,15}$ ]]; then printf '%s' "$1"; else printf '"%s"' "$(json_escape "$1")"; fi
}

cfg_path() {  # configuration paths are always written as absolute paths
    local p=$1
    if [[ $p == /* ]]; then printf '%s' "$p"; else printf '%s' "$PWD/$p"; fi
}

# ExecStart has its own quoting, specifier and environment expansion rules.
# WorkingDirectory takes a single path and only expands specifiers.
unit_argument() {
    local s=$1
    s=${s//\\/\\\\}
    s=${s//\"/\\\"}
    s=${s//%/%%}
    # systemd expands environment variables in the arguments, not the executable.
    if [ "${2:-}" != executable ]; then s=${s//\$/\$\$}; fi
    printf '"%s"' "$s"
}

BACKUP_DIR=""
backup_file() {
    local file=$1
    [ -e "$file" ] || return 0
    if [ -z "$BACKUP_DIR" ]; then
        BACKUP_DIR=$(mktemp -d "${VALUE[config_dir]%/}/backup-$(date +%Y%m%d-%H%M%S)-XXXXXX") || die "cannot create backup directory"
    fi
    cp -p "$file" "$BACKUP_DIR/" || die "cannot back up $file"
}

write_file() {  # write_file PATH [MODE] <<< content (atomic, with backup)
    local file=$1 mode=${2:-600} tmp
    [ ! -e "$file" ] || [ -f "$file" ] || die "expected a regular file at $file"
    backup_file "$file"
    tmp=$(mktemp "${file}.XXXXXX") || die "cannot write next to $file"
    if ! cat >"$tmp" || ! chmod "$mode" "$tmp" || ! mv -f "$tmp" "$file"; then
        rm -f -- "$tmp"
        die "cannot replace $file"
    fi
}

# ----- main ----------------------------------------------------------------

while [ $# -gt 0 ]; do
    case $1 in
        --answers) shift; [ $# -gt 0 ] || die "--answers needs a file"; ANSWERS_FILE=$1 ;;
        --non-interactive) INTERACTIVE=0 ;;
        --ip-helper) IP_HELPER_ONLY=1 ;;
        --force) FORCE=1 ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; die "unknown option: $1" ;;
    esac
    shift
done

[ -n "$ANSWERS_FILE" ] && load_answers "$ANSWERS_FILE"
# ADCHPP_SETUP_FORCE_INTERACTIVE lets the tests feed prompts through a pipe.
[ -t 0 ] || [ -n "${ADCHPP_SETUP_FORCE_INTERACTIVE:-}" ] || INTERACTIVE=0

if [ "$IP_HELPER_ONLY" -eq 1 ]; then
    ip_helper
    exit 0
fi

say "ADCH++ Experimental first-time setup"
say "Press Enter to accept the value in brackets."

# --- where things live
heading "Locations"
default_program=""
for candidate in "$PWD" "$SELF_DIR/.." "$SELF_DIR"; do
    if [ -x "$candidate/adchppd" ]; then default_program=$(cd "$candidate" && pwd); break; fi
done
[ -n "$default_program" ] || default_program=$PWD
ask program_dir "Program directory (contains adchppd and the plugin libraries)" "$default_program" path
[ -x "${VALUE[program_dir]}/adchppd" ] || warn "adchppd was not found in ${VALUE[program_dir]}; continuing anyway"
VALUE[program_dir]=$(cd "${VALUE[program_dir]}" 2>/dev/null && pwd || printf '%s' "${VALUE[program_dir]}")
ask config_dir "Configuration directory (must be an absolute path)" "${VALUE[program_dir]}/config" path
[[ ${VALUE[config_dir]} == /* ]] || die "the configuration directory must be an absolute path"
ask script_dir "Lua script directory" "${VALUE[program_dir]}/Scripts" path
ask cert_dir "TLS certificate directory" "${VALUE[program_dir]}/certs" path

if [ -e "${VALUE[config_dir]}/adchpp.xml" ]; then
    say "A configuration already exists in ${VALUE[config_dir]}: every file this script replaces is copied to a backup folder first."
fi

ip_helper

# --- hub identity
heading "Hub"
ask hub_name "Hub name" "ADCH++" textreq
ask hub_description "Hub description" "ADCH++ hub" text
ask owner "Owner name (shown to users, may be empty)" "" text
ask website "Website (may be empty)" "" text
ask network "Network name for hub lists (may be empty)" "" text
ask topic "Topic (overrides the description for users, may be empty)" "" text

# --- network
heading "Network"
ask port "TCP port" 2780 int:1:65535
if port_in_use "${VALUE[port]}"; then warn "something is already accepting connections on port ${VALUE[port]}"; fi
dual_default=0; [ $((HAVE_GLOBAL6 + HAVE_ULA6)) -gt 0 ] && dual_default=1
ask ipv4_enabled "Listen on IPv4?" 1 bool
ask ipv6_enabled "Listen on IPv6?" "$dual_default" bool
{ [ "${VALUE[ipv4_enabled]}" = 1 ] || [ "${VALUE[ipv6_enabled]}" = 1 ]; } || die "enable IPv4, IPv6 or both"
if [ "${VALUE[ipv4_enabled]}" = 1 ]; then
    ask bind_address4 "IPv4 address to bind (0.0.0.0 = all interfaces)" 0.0.0.0 ip4
    ask hub_address4 "Hub's IPv4 address or name as clients reach it (may be empty)" "$BEST4" hostopt
fi
if [ "${VALUE[ipv6_enabled]}" = 1 ]; then
    ask bind_address6 "IPv6 address to bind (:: = all interfaces)" "::" ip6
    ask hub_address6 "Hub's IPv6 address or name as clients reach it (may be empty)" "$BEST6" hostopt
fi
[ -n "${VALUE[hub_address4]:-}" ] && dns_check "${VALUE[hub_address4]}" 4 "$PUBLIC4"
[ -n "${VALUE[hub_address6]:-}" ] && dns_check "${VALUE[hub_address6]}" 6 "$PUBLIC6"

ask tls_enabled "Encrypt connections with TLS (adcs://)?" 1 bool
if [ "${VALUE[tls_enabled]}" = 1 ]; then
    ask tls_min_version "Minimum TLS version (2 = TLS 1.2, 3 = TLS 1.3)" 2 int:2:3
    ask tls_generate "Generate a new self-signed certificate now?" 1 bool
    if [ "${VALUE[tls_generate]}" = 1 ]; then
        ask tls_common_name "Certificate common name (host name or IP clients use)" "${VALUE[hub_address4]:-${VALUE[hub_address6]:-$(hostname 2>/dev/null || echo localhost)}}" host
    else
        ask tls_certificate "Path of the certificate (PEM)" "${VALUE[cert_dir]}/cacert.pem" path
        ask tls_private_key "Path of the private key (PEM)" "${VALUE[cert_dir]}/privkey.pem" path
        ask tls_trusted_path "Trusted certificate directory" "${VALUE[cert_dir]}/trusted/" path
    fi
fi

# --- plugins
heading "Plugins"
ask plugin_script "Script (Lua scripts: accounts, commands, bans...)" 1 bool
ask plugin_bloom "Bloom (saves upload bandwidth)" 1 bool
hbri_default=0
if [ "${VALUE[ipv4_enabled]}" = 1 ] && [ "${VALUE[ipv6_enabled]}" = 1 ] && [ $HAVE_PUBLIC4 -eq 1 ] && [ $HAVE_GLOBAL6 -eq 1 ]; then hbri_default=1; fi
ask plugin_hbri "HBRI (validates dual-stack IPv4/IPv6 clients; needs IPv4 and IPv6 on the same port)" "$hbri_default" bool
ask plugin_rtf0 "RTF0 (rich text chat)" 1 bool
ask plugin_bbs0 "BBS0 (bulletin boards)" 1 bool

if [ "${VALUE[plugin_hbri]}" = 1 ]; then
    { [ "${VALUE[ipv4_enabled]}" = 1 ] && [ "${VALUE[ipv6_enabled]}" = 1 ]; } \
        || die "HBRI needs IPv4 and IPv6 listeners on the same port: set ipv4_enabled=1 and ipv6_enabled=1"
    ask hbri_address4 "HBRI validation IPv4 address or name" "${VALUE[hub_address4]:-}" hostopt
    ask hbri_address6 "HBRI validation IPv6 address or name" "${VALUE[hub_address6]:-}" hostopt
    { [ -n "${VALUE[hbri_address4]}" ] && [ -n "${VALUE[hbri_address6]}" ]; } \
        || die "HBRI needs both validation addresses (set hbri_address4/6 or hub_address4/6)"
    ask hbri_token_lifetime "Seconds a client has to answer the HBRI challenge" 20 int:2:120
fi

if [ "${VALUE[plugin_script]}" = 1 ]; then
    heading "Lua scripts (access.lua is always loaded)"
    ask script_bans "Bans" 1 bool
    ask script_guard "Guard (flood and connection limits)" 1 bool
    ask script_op "Operator commands" 1 bool
    ask script_bot "Hub bot" 1 bool
    ask script_history "Chat history" 1 bool
    ask script_texts "Texts (MOTD, rules, about)" 1 bool
    ask script_community "Community features (help, notices, reports)" 1 bool

    heading "Hub policy"
    ask max_users "Maximum number of unregistered users (-1 = no limit)" -1 int:-1:1000000
    ask allow_reg "Let users register themselves with +mypass?" 1 bool
    ask allow_nick_change "Let registered users connect with another nick?" 1 bool
    ask op_level "Minimum level of operators" 3 int:1:10000
    ask min_chat_level "Minimum level to chat" 0 int:0:10000
    ask min_main_chat_level "Minimum level to chat in main chat" 0 int:0:10000
    ask min_download_level "Minimum level to download" 0 int:0:10000
    ask min_search_level "Minimum level to search" 0 int:0:10000
    ask announce_cfg "Announce hub setting changes in main chat?" 1 bool
    ask pass_in_list "Show passwords of lower-level users to operators in +listregs?" 0 bool
    ask send_version "Show the hub version and host OS at login?" 1 bool
    if [ "${VALUE[script_bot]}" = 1 ]; then
        ask bot_name "Hub bot name (no spaces)" "Bot" name
        ask bot_description "Hub bot description" "" text
        ask bot_email "Hub bot e-mail" "" text
    fi
    if [ "${VALUE[script_history]}" = 1 ]; then
        ask history_max "Chat messages to keep" 500 int:0:100000
        ask history_default "Messages shown by +history by default" 50 int:0:100000
        ask history_connect "Messages shown to users when they connect" 10 int:0:100000
    fi
fi

if [ "${VALUE[plugin_bbs0]}" = 1 ]; then
    heading "Bulletin boards"
    ask bbs0_board_name "First board id (letters, digits, - and _)" general name
    [[ ${VALUE[bbs0_board_name]} =~ ^[A-Za-z0-9_-]+$ ]] || die "the board id may only contain letters, digits, - and _"
    ask bbs0_board_title "Board title" "General discussion" textreq
    ask bbs0_board_description "Board description" "Anything about this hub" text
    ask bbs0_board_subscribe "Who may read it (guest, registered, operator, superuser, owner, none)" guest perm
    ask bbs0_board_post "Who may post and reply" registered perm
    ask bbs0_max_posts "Maximum posts per board" 5000 int:1:1000000
    ask bbs0_post_interval "Seconds a user must wait between posts" 60 int:0:86400
    ask bbs0_max_subscriptions "Maximum boards a user can follow" 8 int:1:1000
    ask bbs0_compact_every "Compact the index after this many changes" 256 int:1:1000000
fi

heading "Advanced limits"
ask advanced "Review the connection limits and timeouts?" 0 bool
# Without review the limits are not asked, but an answers file may still set them.
saved_interactive=$INTERACTIVE
[ "${VALUE[advanced]}" = 1 ] || INTERACTIVE=0
if :; then
    ask max_command_size "Maximum command size in bytes (0 = unlimited)" 32768 int:0:16777216
    ask buffer_size "Initial buffer size per user in bytes (at least 256)" 4096 int:256:16777216
    ask max_buffer_size "Maximum outgoing buffer per user in bytes" 65536 int:256:268435456
    ask overflow_timeout "Milliseconds before an overflowing user is disconnected" 60000 int:1000:3600000
    ask overflow_limit "Percentage of users allowed to overflow before logins are refused" 25 int:1:100
    ask disconnect_timeout "Milliseconds to flush a user's data before disconnecting" 10000 int:100:600000
    ask log_timeout "Milliseconds a login may take" 10000 int:1000:600000
fi
INTERACTIVE=$saved_interactive
[ "${VALUE[max_buffer_size]}" -ge "${VALUE[buffer_size]}" ] || die "max_buffer_size must not be smaller than buffer_size"

ask log_enabled "Write a log file?" 1 bool
ask log_file "Log file (strftime patterns allowed)" "${VALUE[program_dir]}/logs/adchpp%Y%m.log" path

if [ "${VALUE[plugin_script]}" = 1 ] && [ "${VALUE[script_texts]}" = 1 ]; then
    heading "Texts (one line each; use \\n for a line break; leave empty to skip)"
    ask motd "Message of the day" "" text
    ask rules "Rules" "" text
    ask about "About this hub" "" text
fi

heading "First administrator"
ask admin_create "Create the first administrator account?" 1 bool
if [ "${VALUE[admin_create]}" = 1 ]; then
    [ "${VALUE[plugin_script]}" = 1 ] || die "accounts are handled by the Script plugin: enable plugin_script or skip the administrator"
    ask admin_nick "Administrator nickname" admin name
    ask admin_level "Administrator level" 10 int:1:10000
    password=${ADCHPP_ADMIN_PASSWORD:-${ANSWER[admin_password]:-}}
    if [ -z "$password" ]; then
        [ "$INTERACTIVE" -eq 1 ] || die "give the administrator password through ADCHPP_ADMIN_PASSWORD or admin_password"
        while :; do
            printf 'Administrator password: ' >&2; IFS= read -rs password; echo >&2
            printf 'Repeat the password: ' >&2; IFS= read -rs again; echo >&2
            { [ -n "$password" ] && [ "$password" = "$again" ]; } && break
            echo "  Empty or different, try again." >&2
        done
    fi
    has_control "$password" && die "the password must not contain control characters"
    [ -n "$password" ] || die "the administrator password is empty"
fi

heading "Extras"
ask open_firewall "Show the firewall commands for the hub port?" 1 bool
ask install_service "Create a systemd service file?" 0 bool

# ----- confirm -------------------------------------------------------------

heading "Summary"
say "Configuration:   ${VALUE[config_dir]}"
say "Hub:             ${VALUE[hub_name]} on port ${VALUE[port]} (IPv4: ${VALUE[ipv4_enabled]}, IPv6: ${VALUE[ipv6_enabled]}, TLS: ${VALUE[tls_enabled]})"
plugins=""
for p in script bloom hbri rtf0 bbs0; do [ "${VALUE[plugin_$p]}" = 1 ] && plugins+="$p "; done
say "Plugins:         ${plugins:-none}"
[ "${VALUE[plugin_hbri]}" = 1 ] && say "HBRI addresses:  ${VALUE[hbri_address4]} / ${VALUE[hbri_address6]}, token lifetime ${VALUE[hbri_token_lifetime]} s"
if [ "$INTERACTIVE" -eq 1 ]; then
    ask confirm_write "Write these files now?" 1 bool
    [ "${VALUE[confirm_write]}" = 1 ] || { say "Nothing was written."; exit 0; }
fi

# ----- write ---------------------------------------------------------------

heading "Writing"
mkdir -p "${VALUE[config_dir]}" 2>/dev/null && [ -w "${VALUE[config_dir]}" ]     || die "cannot write to ${VALUE[config_dir]}: run the script as a user that may create it (for /etc/adchpp use sudo)"
if [[ $OSTYPE == linux* ]]; then
    # Hold the daemon/editor lock for the full write, including certificate rotation.
    command -v flock >/dev/null || die "flock from util-linux is required to lock the configuration"
    exec 9<"${VALUE[config_dir]}" || die "cannot open configuration directory"
    flock -n 9 || die "cannot lock configuration directory; stop the hub or other editor first"
fi
mkdir -p "$(dirname "${VALUE[log_file]}")" 2>/dev/null || true

# TLS
cert_path=""; key_path=""; trusted_path=""
if [ "${VALUE[tls_enabled]}" = 1 ]; then
    if [ "${VALUE[tls_generate]}" = 1 ]; then
        command -v openssl >/dev/null 2>&1 || die "openssl was not found: install it, or set tls_generate=0 and supply your own certificate"
        certdir=${VALUE[cert_dir]}
        mkdir -p "$certdir/trusted" || die "cannot create $certdir"
        for f in cacert.pem privkey.pem dhparam.pem; do
            [ -e "$certdir/$f" ] && { [ "$FORCE" -eq 1 ] || [ "$INTERACTIVE" -eq 0 ] || die "$certdir/$f already exists; remove it or use --force"; }
        done
        cn=${VALUE[tls_common_name]}
        if valid_ip4 "$cn" || valid_ip6 "$cn"; then san="IP:$cn"; else san="DNS:$cn"; fi
        for extra in "${VALUE[hub_address4]:-}" "${VALUE[hub_address6]:-}"; do
            [ -n "$extra" ] || continue
            if valid_ip4 "$extra" || valid_ip6 "$extra"; then s="IP:$extra"; else s="DNS:$extra"; fi
            case ",$san," in *",$s,"*) ;; *) san="$san,$s" ;; esac
        done
        tmpdir=$(mktemp -d) || die "cannot create a temporary directory"
        trap 'rm -rf "$tmpdir"' EXIT
        # openssl runs inside the temporary directory with bare file names, which also works with native
        # Windows builds of openssl under Git bash.
        err=$(cd "$tmpdir" && openssl req -x509 -newkey rsa:3072 -sha256 -nodes -days 1095 -subj "/CN=$cn"             -addext "subjectAltName=$san" -addext "basicConstraints=critical,CA:FALSE"             -addext "keyUsage=critical,digitalSignature,keyEncipherment" -addext "extendedKeyUsage=serverAuth"             -keyout privkey.pem -out cacert.pem 2>&1 >/dev/null) || die "openssl could not create the certificate: $err"
        err=$(cd "$tmpdir" && openssl genpkey -genparam -algorithm DH -pkeyopt group:ffdhe2048 -out dhparam.pem 2>&1 >/dev/null)             || die "openssl could not create the DH parameters: $err"
        (cd "$tmpdir" && openssl x509 -in cacert.pem -noout -checkend 0 >/dev/null) || die "the new certificate is not valid"
        [ "$(cd "$tmpdir" && openssl x509 -in cacert.pem -noout -pubkey | openssl pkey -pubin -outform DER 2>/dev/null | cksum)" =           "$(cd "$tmpdir" && openssl pkey -in privkey.pem -pubout -outform DER 2>/dev/null | cksum)" ] || die "the new certificate and key do not match"
        write_file "$certdir/cacert.pem" 644 <"$tmpdir/cacert.pem" || die "cannot install certificate"
        write_file "$certdir/privkey.pem" 600 <"$tmpdir/privkey.pem" || die "cannot install private key"
        write_file "$certdir/dhparam.pem" 644 <"$tmpdir/dhparam.pem" || die "cannot install DH parameters"
        cert_path="$certdir/cacert.pem"; key_path="$certdir/privkey.pem"; trusted_path="$certdir/trusted/"
        say "TLS files created in $certdir (the private key is unencrypted; keep it readable only by the hub user)."
    else
        cert_path=${VALUE[tls_certificate]}; key_path=${VALUE[tls_private_key]}; trusted_path=${VALUE[tls_trusted_path]}
        [ -r "$cert_path" ] || warn "certificate not readable yet: $cert_path"
        [ -r "$key_path" ] || warn "private key not readable yet: $key_path"
    fi
fi

# adchpp.xml
server="<Server Port=\"${VALUE[port]}\""
[ "${VALUE[ipv4_enabled]}" = 1 ] && server+=" BindAddress4=\"$(xml_escape "${VALUE[bind_address4]}")\""
[ "${VALUE[ipv6_enabled]}" = 1 ] && server+=" BindAddress6=\"$(xml_escape "${VALUE[bind_address6]}")\""
[ "${VALUE[ipv4_enabled]}" = 1 ] && [ -n "${VALUE[hub_address4]:-}" ] && server+=" HubAddress4=\"$(xml_escape "${VALUE[hub_address4]}")\""
[ "${VALUE[ipv6_enabled]}" = 1 ] && [ -n "${VALUE[hub_address6]:-}" ] && server+=" HubAddress6=\"$(xml_escape "${VALUE[hub_address6]}")\""
if [ "${VALUE[tls_enabled]}" = 1 ]; then
    server+=" TLS=\"1\" Certificate=\"$(xml_escape "$(cfg_path "$cert_path")")\" PrivateKey=\"$(xml_escape "$(cfg_path "$key_path")")\""
    server+=" TrustedPath=\"$(xml_escape "$(cfg_path "$trusted_path")")\""
    [ "${VALUE[tls_generate]}" = 1 ] && server+=" DHParams=\"$(xml_escape "$(cfg_path "${VALUE[cert_dir]}/dhparam.pem")")\""
    server+=" MinVersion=\"${VALUE[tls_min_version]}\" SecurityLevel=\"2\""
fi
server+="/>"

plugin_lines=""
[ "${VALUE[plugin_script]}" = 1 ] && plugin_lines+=$'\t\t<Plugin>Script</Plugin>\n'
[ "${VALUE[plugin_bloom]}" = 1 ] && plugin_lines+=$'\t\t<Plugin>Bloom</Plugin>\n'
[ "${VALUE[plugin_hbri]}" = 1 ] && plugin_lines+=$'\t\t<Plugin>HBRI</Plugin>\n'
[ "${VALUE[plugin_rtf0]}" = 1 ] && plugin_lines+=$'\t\t<Plugin>RTF0</Plugin>\n'
[ "${VALUE[plugin_bbs0]}" = 1 ] && plugin_lines+=$'\t\t<Plugin>BBS0</Plugin>\n'

write_file "${VALUE[config_dir]}/adchpp.xml" <<EOF
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<!-- Written by setup.sh. See etc/adchpp.xml in the source tree for every option. -->
<ADCHubPlusPlus>
	<Settings>
		<HubName type="string">$(xml_text "${VALUE[hub_name]}")</HubName>
		<Description type="string">$(xml_text "${VALUE[hub_description]}")</Description>
		<Log type="int">${VALUE[log_enabled]}</Log>
		<LogFile type="string">$(xml_text "$(cfg_path "${VALUE[log_file]}")")</LogFile>
		<MaxCommandSize type="int">${VALUE[max_command_size]}</MaxCommandSize>
		<BufferSize type="int">${VALUE[buffer_size]}</BufferSize>
		<MaxBufferSize type="int">${VALUE[max_buffer_size]}</MaxBufferSize>
		<OverflowTimeout type="int">${VALUE[overflow_timeout]}</OverflowTimeout>
		<OverflowLimit type="unsignedByte">${VALUE[overflow_limit]}</OverflowLimit>
		<DisconnectTimeout type="int">${VALUE[disconnect_timeout]}</DisconnectTimeout>
		<LogTimeout type="int">${VALUE[log_timeout]}</LogTimeout>
	</Settings>

	<Servers>
		$server
	</Servers>

	<Plugins Path="$(xml_escape "$(cfg_path "${VALUE[program_dir]}/")")">
$plugin_lines	</Plugins>
</ADCHubPlusPlus>
EOF

# Script.xml
if [ "${VALUE[plugin_script]}" = 1 ]; then
    scripts="		<Script>access.lua</Script>"$'\n'
    [ "${VALUE[script_bans]}" = 1 ] && scripts+=$'\t\t<Script>access.bans.lua</Script>\n'
    [ "${VALUE[script_guard]}" = 1 ] && scripts+=$'\t\t<Script>access.guard.lua</Script>\n'
    [ "${VALUE[script_op]}" = 1 ] && scripts+=$'\t\t<Script>access.op.lua</Script>\n'
    [ "${VALUE[script_bot]}" = 1 ] && scripts+=$'\t\t<Script>access.bot.lua</Script>\n'
    [ "${VALUE[script_history]}" = 1 ] && scripts+=$'\t\t<Script>history.lua</Script>\n'
    [ "${VALUE[script_texts]}" = 1 ] && scripts+=$'\t\t<Script>texts.lua</Script>\n'
    [ "${VALUE[script_community]}" = 1 ] && scripts+=$'\t\t<Script>community.lua</Script>\n'
    scripts=${scripts#$'\t\t'}
    write_file "${VALUE[config_dir]}/Script.xml" <<EOF
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<!--Ensure that you load the scripts in this order so that they work correctly.-->
<ScriptPlugin>
	<Engine language="lua" scriptPath="$(xml_escape "$(cfg_path "${VALUE[script_dir]}/")")">
		$scripts	</Engine>
</ScriptPlugin>
EOF
    [ -d "${VALUE[script_dir]}" ] || warn "the script directory does not exist yet: ${VALUE[script_dir]} (copy plugins/Script/examples there)"
fi

# HBRI.xml
if [ "${VALUE[plugin_hbri]}" = 1 ]; then
    write_file "${VALUE[config_dir]}/HBRI.xml" <<EOF
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<HBRI>
	<Settings Enabled="1" Address4="$(xml_escape "${VALUE[hbri_address4]}")" Address6="$(xml_escape "${VALUE[hbri_address6]}")" Port="${VALUE[port]}" TokenLifetime="${VALUE[hbri_token_lifetime]}"/>
</HBRI>
EOF
fi

# RTF0.xml
[ "${VALUE[plugin_rtf0]}" = 1 ] && write_file "${VALUE[config_dir]}/RTF0.xml" <<EOF
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<RTF0>
	<Enabled>1</Enabled>
</RTF0>
EOF

# BBS0.xml
if [ "${VALUE[plugin_bbs0]}" = 1 ]; then
    write_file "${VALUE[config_dir]}/BBS0.xml" <<EOF
<?xml version="1.0" encoding="utf-8" standalone="yes"?>
<BBS0>
	<Settings Enabled="1" IndexFile="BBS0.index" MaxPostsPerBoard="${VALUE[bbs0_max_posts]}" PostInterval="${VALUE[bbs0_post_interval]}" MaxSubscriptions="${VALUE[bbs0_max_subscriptions]}" CompactEvery="${VALUE[bbs0_compact_every]}"/>
	<Boards>
		<Board Name="$(xml_escape "${VALUE[bbs0_board_name]}")"
			Title="$(xml_escape "${VALUE[bbs0_board_title]}")"
			Description="$(xml_escape "${VALUE[bbs0_board_description]}")"
			MaxSize="262144"
			ReplayDays="90"
			Subscribe="${VALUE[bbs0_board_subscribe]}"
			Post="${VALUE[bbs0_board_post]}"
			Reply="${VALUE[bbs0_board_post]}"
			WithdrawOwn="registered"
			WithdrawAny="operator"/>
	</Boards>
</BBS0>
EOF
fi

# Lua settings and texts
if [ "${VALUE[plugin_script]}" = 1 ]; then
    entries=()
    add() { entries+=("\"$1\":$(json_value "$2")"); }
    add owner "${VALUE[owner]}"; add website "${VALUE[website]}"; add network "${VALUE[network]}"; add topic "${VALUE[topic]}"
    add maxusers "${VALUE[max_users]}"; add allowreg "${VALUE[allow_reg]}"; add allownickchange "${VALUE[allow_nick_change]}"
    add oplevel "${VALUE[op_level]}"; add minchatlevel "${VALUE[min_chat_level]}"; add minmainchatlevel "${VALUE[min_main_chat_level]}"
    add mindownloadlevel "${VALUE[min_download_level]}"; add minsearchlevel "${VALUE[min_search_level]}"
    add announcecfg "${VALUE[announce_cfg]}"; add passinlist "${VALUE[pass_in_list]}"; add sendversion "${VALUE[send_version]}"
    if [ "${VALUE[tls_enabled]}" = 1 ]; then scheme=adcs; else scheme=adc; fi
    address=${VALUE[hub_address4]:-${VALUE[hub_address6]:-}}
    [[ $address == *:* ]] && address="[$address]"
    [ -n "$address" ] && add address "$scheme://$address:${VALUE[port]}"
    if [ "${VALUE[script_bot]}" = 1 ]; then add botname "${VALUE[bot_name]}"; add botdescription "${VALUE[bot_description]}"; add botemail "${VALUE[bot_email]}"; fi
    if [ "${VALUE[script_history]}" = 1 ]; then add history_max "${VALUE[history_max]}"; add history_default "${VALUE[history_default]}"; add history_connect "${VALUE[history_connect]}"; fi
    { printf '{'; ( IFS=,; printf '%s' "${entries[*]}" ); printf '}\n'; } | write_file "${VALUE[config_dir]}/settings.txt" || exit 1

    if [ "${VALUE[script_texts]}" = 1 ]; then
        for text in motd rules about; do
            [ -n "${VALUE[$text]}" ] || continue
            printf '%b\n' "${VALUE[$text]}" | write_file "${VALUE[config_dir]}/$text.txt" || exit 1
        done
    fi
fi

# Administrator
if [ "${VALUE[admin_create]}" = 1 ]; then
    users="${VALUE[config_dir]}/users.txt"
    if [ -s "$users" ] && [ "$FORCE" -eq 0 ]; then
        warn "$users already has accounts; the administrator was not added (use --force to replace them, or +regnick in the hub)"
    else
        printf '[{"nick":"%s","password":"%s","level":%s,"regby":"%s","regtime":%s}]\n' \
            "$(json_escape "${VALUE[admin_nick]}")" "$(json_escape "$password")" "${VALUE[admin_level]}" \
            "$(json_escape "${VALUE[admin_nick]}")" "$(date +%s)" | write_file "$users" 600 || exit 1
        say "Administrator '${VALUE[admin_nick]}' saved (level ${VALUE[admin_level]})."
    fi
fi

# Service file
if [ "${VALUE[install_service]}" = 1 ]; then
    unit="${VALUE[program_dir]}/adchpp.service"
    program=$(cfg_path "${VALUE[program_dir]}")
    service_user=$(id -un) || die "cannot determine service account"
    if [ "$EUID" -eq 0 ]; then
        service_user=adchpp
        warn "Before installing the unit, choose an unprivileged User= and give it access to the configuration and data files."
    fi
    write_file "$unit" 644 <<EOF
[Unit]
Description=ADCH++ Experimental hub
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=$service_user
UMask=0077
WorkingDirectory=${program//%/%%}
ExecStart=$(unit_argument "$program/adchppd" executable) -c $(unit_argument "${VALUE[config_dir]}")
Restart=on-failure
NoNewPrivileges=true

[Install]
WantedBy=multi-user.target
EOF
    say "Service file written: $unit"
    printf '  To use it: sudo cp %q /etc/systemd/system/ && sudo systemctl enable --now adchpp\n' "$unit"
    say "  Review User=$service_user and directory permissions before installing."
fi

if [ "${VALUE[open_firewall]}" = 1 ]; then
    say "Firewall: allow TCP ${VALUE[port]} inbound, for example:"
    say "  ufw:       sudo ufw allow ${VALUE[port]}/tcp"
    say "  firewalld: sudo firewall-cmd --permanent --add-port=${VALUE[port]}/tcp && sudo firewall-cmd --reload"
    [ "${VALUE[ipv4_enabled]}" = 1 ] && say "  Router:    forward TCP ${VALUE[port]} to this machine for IPv4"
    [ "${VALUE[ipv6_enabled]}" = 1 ] && say "  IPv6:      allow TCP ${VALUE[port]} to this machine in the router's IPv6 firewall"
fi

heading "Done"
[ -n "$BACKUP_DIR" ] && say "Replaced files were backed up in $BACKUP_DIR"
say "Start the hub with:"
printf '  cd %q && ./adchppd -c %q\n' "${VALUE[program_dir]}" "${VALUE[config_dir]}"
exit 0
