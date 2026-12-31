#!/bin/sh
# Installs the Target Tool of Agent Local Remote on this Linux PC, repairs it, or updates it.
#
#   sh setup.sh [--port <number>] [--user <name>] [--new-password]
#   sh setup.sh --remove
#
# --remove deletes everything that the setup made. The last Controller does the same with "alr remove". For
# that, the setup puts a copy of this script beside the program.
#
# It needs no internet. A second run keeps the Controllers, the Tools Password, the port and the user.
# docs/setup-linux.md of the project has more details.
# shellcheck disable=SC2015 # "a && b || stop" is correct, because stop is also for a failure of b.
set -u
LC_ALL=C
export LC_ALL
umask 022

DEFAULT_PORT=47820
PROGRAM_FOLDER=/opt/alr
PROGRAM=$PROGRAM_FOLDER/bin/alr-target
STATE=/var/lib/alr
SERVICE=alr-target
SCRIPT=$PROGRAM_FOLDER/bin/setup.sh
UNIT=/etc/systemd/system/$SERVICE.service
LOCAL_NETWORKS="10.0.0.0/8 172.16.0.0/12 192.168.0.0/16 169.254.0.0/16"

say() { printf '%s\n' "$*"; }
stop() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}
has() { command -v "$1" >/dev/null 2>&1; }

usage() {
    say "usage: sh setup.sh [--port <number>] [--user <name>] [--new-password]"
    say "       sh setup.sh --remove"
    say ""
    say "  --port <number>  the TCP port, 1 to 65535. The default is $DEFAULT_PORT"
    say "  --user <name>    commands run as this user. The default is the person who runs the setup"
    say "  --new-password   choose a new Tools Password. The connected Controllers keep their access"
    say "  --remove         delete the service, the program, all settings and the firewall rules"
}

is_port() {
    case $1 in
    '' | *[!0-9]* | 0* | ??????*) return 1 ;;
    esac
    [ "$1" -le 65535 ]
}

read_options() {
    port='' user='' new_password=no remove=no
    while [ $# -gt 0 ]; do
        case $1 in
        --port)
            [ $# -ge 2 ] && is_port "$2" || stop "--port needs a number from 1 to 65535."
            port=$2
            shift 2
            ;;
        --user)
            [ $# -ge 2 ] && [ -n "$2" ] || stop "--user needs a name."
            user=$2
            shift 2
            ;;
        --new-password)
            new_password=yes
            shift
            ;;
        --remove)
            [ $# -eq 1 ] && [ -z "$port$user" ] && [ "$new_password" = no ] || stop "--remove has no other option."
            remove=yes
            shift
            ;;
        --help | -h)
            usage
            exit 0
            ;;
        *)
            usage >&2
            stop "The option $1 is unknown."
            ;;
        esac
    done
}

# Checks that change nothing and need no rights.
check_system() {
    [ "$(uname -s)" = Linux ] || stop "This setup is for Linux. Use setup.ps1 on Windows."
    case $(uname -m) in
    x86_64 | amd64) kit=$kit_folder/linux-x64/alr-target ;;
    aarch64 | arm64) kit=$kit_folder/linux-arm64/alr-target ;;
    *) stop "The Setup Kit has no program for the processor $(uname -m). It supports x86-64 and ARM64." ;;
    esac
    [ "$remove" = yes ] || [ -f "$kit" ] || stop "The Setup Kit is not complete. This file is missing: $kit"
    if [ ! -d /run/systemd/system ] || ! has systemctl; then
        stop "This system has no supported service manager. The Target Tool needs systemd. Nothing was changed."
    fi
}

# The rest needs root. The person types the account password here, not the Tools Password.
become_root() {
    [ "$(id -u)" -ne 0 ] || return 0
    if has sudo; then
        say "The setup needs root. sudo possibly asks for the password of your account."
        exec sudo -- /bin/sh "$kit_folder/setup.sh" "$@"
    fi
    if has doas; then
        exec doas /bin/sh "$kit_folder/setup.sh" "$@"
    fi
    stop "The setup needs root. Run it as root: su -c \"sh '$kit_folder/setup.sh' --user $(id -un)\""
}

# One value of the service file of an earlier setup.
old_setting() {
    [ -f "$UNIT" ] || return 0
    sed -n "s/^# $1=//p" "$UNIT" | head -n 1
}

select_user() {
    [ -n "$user" ] || user=$(old_setting user)
    # Only --user permits root, because a person who is root all the time is rare.
    [ -n "$user" ] || user=$(say "${SUDO_USER:-${DOAS_USER:-}}" | grep -v '^root$')
    if [ -z "$user" ]; then
        stop "Which user must run the commands of the AI agent? Give the name: sh setup.sh --user <name>"
    fi
    # The name goes into the service file.
    case $user in
    -* | *[!A-Za-z0-9._-]*) stop "The user name $user has a character that the setup does not support." ;;
    esac
    # The program is static, so it sees only this file.
    grep -q "^$user:" /etc/passwd || stop "The user $user is not in /etc/passwd. Only local accounts are supported."
}

version_of() { "$1" --version 2>/dev/null | sed -n 's/^alr-target //p'; }

# The older one of two versions.
older() { printf '%s\n%s\n' "$1" "$2" | sort -t . -k 1,1n -k 2,2n -k 3,3n | head -n 1; }

install_program() {
    mkdir -p "$PROGRAM_FOLDER/bin" && chown root:root "$PROGRAM_FOLDER" "$PROGRAM_FOLDER/bin" &&
        chmod 755 "$PROGRAM_FOLDER" "$PROGRAM_FOLDER/bin" || stop "The folder $PROGRAM_FOLDER cannot be made."
    # The kit can be on a drive that does not permit programs, so the copy runs and not the kit.
    # A new name, because a program that runs cannot be written.
    cp "$kit" "$PROGRAM.new" && chown root:root "$PROGRAM.new" && chmod 755 "$PROGRAM.new" ||
        stop "The program cannot be copied to $PROGRAM_FOLDER."
    has restorecon && restorecon "$PROGRAM.new" >/dev/null 2>&1
    new=$(version_of "$PROGRAM.new")
    if [ -z "$new" ]; then
        rm -f "$PROGRAM.new"
        stop "The program of the Setup Kit does not work on this PC."
    fi
    old=$(version_of "$PROGRAM")
    if [ -n "$old" ] && [ "$old" != "$new" ] && [ "$(older "$old" "$new")" = "$new" ]; then
        rm -f "$PROGRAM.new"
        say "The installed version $old is newer than the Setup Kit ($new). It stays."
        return
    fi
    mv -f "$PROGRAM.new" "$PROGRAM" || stop "The program $PROGRAM cannot be replaced."
    # "alr remove" uses this copy.
    cp "$kit_folder/setup.sh" "$SCRIPT.new" && chown root:root "$SCRIPT.new" && chmod 644 "$SCRIPT.new" &&
        mv -f "$SCRIPT.new" "$SCRIPT" || stop "The setup script cannot be copied to $PROGRAM_FOLDER."
    has restorecon && restorecon "$PROGRAM_FOLDER" "$PROGRAM_FOLDER/bin" "$PROGRAM" "$SCRIPT" >/dev/null 2>&1
    say "Version $new is installed."
}

prepare_state() {
    mkdir -p "$STATE" && chown root:root "$STATE" && chmod 700 "$STATE" || stop "The folder $STATE cannot be made."
    for name in identity.pem trusted_controllers tools_password login_delay; do
        [ -f "$STATE/$name" ] || continue
        chown root:root "$STATE/$name" && chmod 600 "$STATE/$name" || stop "The file $STATE/$name cannot be used."
    done
}

set_password() {
    if [ -s "$STATE/tools_password" ] && [ "$new_password" = no ]; then
        say "The Tools Password stays the same. To change it, use --new-password."
        return
    fi
    say ""
    say "Choose the Tools Password of this PC. Each person who knows it can control this PC."
    tries=3
    until "$PROGRAM" password --state "$STATE"; do
        tries=$((tries - 1))
        [ "$tries" -gt 0 ] || stop "The Tools Password was not set. Run the setup again."
    done
}

write_unit() {
    # KillMode=process: a Job continues after an update of the Target Tool.
    # NoNewPrivileges must not be here, because sudo must work in a command.
    cat >"$UNIT.new" <<END || stop "The service file $UNIT cannot be written."
# Made by setup.sh of Agent Local Remote. A second run of the setup reads these two lines.
# user=$user
# port=$port
[Unit]
Description=Agent Local Remote Target Tool
After=network.target
StartLimitIntervalSec=0

[Service]
ExecStart=$PROGRAM run --state $STATE --port $port --account $user
EnvironmentFile=-/etc/environment
UnsetEnvironment=INVOCATION_ID JOURNAL_STREAM SYSTEMD_EXEC_PID MEMORY_PRESSURE_WATCH MEMORY_PRESSURE_WRITE
Restart=always
RestartSec=2
KillMode=process

[Install]
WantedBy=multi-user.target
END
    chown root:root "$UNIT.new" && chmod 644 "$UNIT.new" && mv -f "$UNIT.new" "$UNIT" ||
        stop "The service file $UNIT cannot be written."
    has restorecon && restorecon "$UNIT" >/dev/null 2>&1
}

start_service() {
    systemctl daemon-reload && systemctl --quiet enable "$SERVICE" && systemctl restart "$SERVICE" ||
        stop "The service cannot start. See: journalctl -u $SERVICE"
}

# All private networks, and a network of this PC with other addresses. A rule of ufw or firewalld has fixed addresses. So a
# rule for only the networks of now would block each Controller after the PC gets an address in another network. The Target
# Tool itself refuses each address outside the networks that this PC has at that time.
networks() {
    # shellcheck disable=SC2086 # One network in each line.
    printf '%s\n' $LOCAL_NETWORKS
    has ip && ip -4 route show scope link 2>/dev/null | while read -r network rest; do
        case $network in
        10.* | 192.168.* | 169.254.* | 172.1[6-9].* | 172.2[0-9].* | 172.3[01].*) ;;
        */*) say "$network" ;;
        esac
    done
}

# change_ufw add|remove <port>
change_ufw() {
    for network in $(networks); do
        if [ "$1" = add ]; then
            ufw allow proto tcp from "$network" to any port "$2" comment alr-target >/dev/null || return 1
        else
            ufw delete allow proto tcp from "$network" to any port "$2" >/dev/null 2>&1
        fi
    done
    return 0
}

# change_firewalld add|remove <port>. Both the rules of now and of the next start, so no reload is necessary.
change_firewalld() {
    zones=$( (firewall-cmd --get-default-zone; firewall-cmd --get-active-zones | grep '^[^ ]' | cut -d ' ' -f 1) | sort -u)
    action=$1
    rule_port=$2
    # One call for all rules, because each call is slow.
    set --
    for network in $(networks); do
        set -- "$@" "--$action-rich-rule=rule family=\"ipv4\" source address=\"$network\" port port=\"$rule_port\" protocol=\"tcp\" accept"
    done
    for zone in $zones; do
        if ! firewall-cmd --quiet --zone="$zone" "$@" 2>/dev/null ||
            ! firewall-cmd --quiet --permanent --zone="$zone" "$@" 2>/dev/null; then
            [ "$action" = remove ] || return 1
        fi
    done
    return 0
}

open_firewall() {
    if has ufw && ufw status 2>/dev/null | grep -q '^Status: active'; then
        firewall=ufw
    elif has firewall-cmd && firewall-cmd --state >/dev/null 2>&1; then
        firewall=firewalld
    else
        say "No supported firewall (ufw, firewalld) is active, so no rule was added."
        say "If this PC has another firewall, open TCP port $port for the local network."
        return
    fi
    if [ -n "$old_port" ] && [ "$old_port" != "$port" ]; then
        "change_$firewall" remove "$old_port"
    fi
    "change_$firewall" add "$port" || stop "The rule cannot be added to the firewall $firewall."
    say "The firewall $firewall permits TCP port $port from the local network."
}

# The rules have the networks of the time of the setup. So this looks for the rules, not for the networks.
remove_firewall_rules() {
    if has ufw; then
        ufw show added 2>/dev/null |
            sed -n "s/^ufw allow from \([^ ]*\) to any port \([0-9]*\) proto tcp comment 'alr-target'\$/\1 \2/p" |
            while read -r network rule_port; do
                ufw delete allow proto tcp from "$network" to any port "$rule_port" >/dev/null </dev/null
            done
        ufw show added 2>/dev/null | grep -q "comment 'alr-target'" && problem "A rule of the firewall ufw stays."
    fi
    has firewall-cmd || return 0
    if ! firewall-cmd --state >/dev/null 2>&1; then
        say "The firewall firewalld does not run, so its rules for TCP port $port stay."
        return 0
    fi
    # shellcheck disable=SC2086 # Without an option, the command changes the rules of now.
    for mode in "" --permanent; do
        for zone in $(firewall-cmd --get-zones); do
            firewall-cmd $mode --zone="$zone" --list-rich-rules 2>/dev/null |
                grep "^rule family=\"ipv4\" source address=\"[^\"]*\" port port=\"$port\" protocol=\"tcp\" accept\$" |
                while read -r rule; do
                    firewall-cmd --quiet $mode --zone="$zone" --remove-rich-rule="$rule" </dev/null ||
                        say "A rule of the firewall firewalld stays: $rule"
                done
        done
    done
}

# The processes that still use the program: the holders of the Jobs. The program file can have a new version.
program_processes() {
    for folder in /proc/[0-9]*; do
        case $(readlink "$folder/exe" 2>/dev/null) in
        "$PROGRAM" | "$PROGRAM (deleted)") say "${folder#/proc/}" ;;
        esac
    done
}

# Stops the holders of the Jobs, and each process that a Job started and that still belongs to it.
stop_jobs() {
    found=" $(program_processes | tr '\n' ' ')"
    [ "$found" != " " ] || return 0
    before=''
    while [ "$found" != "$before" ]; do
        before=$found
        for folder in /proc/[0-9]*; do
            member=${folder#/proc/}
            case $found in *" $member "*) continue ;; esac
            { read -r line <"$folder/stat"; } 2>/dev/null || continue
            # After the name in brackets: the state, the parent, the group and the session.
            # shellcheck disable=SC2086 # The numbers are separate words.
            set -- ${line##*) }
            case $found in *" $2 "* | *" $4 "*) found="$found$member " ;; esac
        done
    done
    # shellcheck disable=SC2086 # The numbers are separate words.
    kill -KILL $found 2>/dev/null
}

problem() {
    printf 'error: %s\n' "$*" >&2
    failed=yes
}

remove_all() {
    failed=no
    port=$(old_setting port)
    is_port "$port" || port=$DEFAULT_PORT
    if [ ! -e "$UNIT" ] && [ ! -e "$PROGRAM_FOLDER" ] && [ ! -e "$STATE" ]; then
        say "The Target Tool is not installed on this PC."
        return
    fi
    if [ -e "$UNIT" ]; then
        systemctl --quiet disable --now "$SERVICE" || problem "The service $SERVICE cannot stop."
    fi
    stop_jobs
    remove_firewall_rules
    rm -f "$UNIT" || problem "The service file $UNIT cannot be deleted."
    systemctl daemon-reload
    systemctl reset-failed "$SERVICE" 2>/dev/null
    for folder in "$PROGRAM_FOLDER" "$STATE"; do
        rm -rf "$folder" || problem "The folder $folder cannot be deleted."
    done
    [ "$failed" = no ] || exit 1
    say "The Target Tool is removed. The service, the program, the settings and the firewall rules are deleted."
}

addresses() {
    if has ip; then
        ip -o -4 addr show scope global 2>/dev/null | sed -n 's/^[0-9]*: *\([^ ]*\) *inet \([0-9.]*\).*/\2 (\1)/p'
    elif has hostname; then
        hostname -I 2>/dev/null | tr ' ' '\n' | grep '^[0-9.]*$'
    fi
}

test_service() {
    tries=15
    until result=$("$PROGRAM" check --state "$STATE" --port "$port" 2>&1); do
        tries=$((tries - 1))
        [ "$tries" -gt 0 ] || stop "The test failed: $result See: journalctl -u $SERVICE"
        sleep 1
    done
    # A program can answer for a moment and then stop.
    systemctl --quiet is-active "$SERVICE" || stop "The service stopped. See: journalctl -u $SERVICE"
    say ""
    say "Test: OK. $result"
    say "Commands run as the user $user."
    say "The IP address of this PC:"
    found=$(addresses)
    if [ -n "$found" ]; then
        say "$found" | sed 's/^/  /'
    else
        say "  unknown. The PC is possibly not connected to a network."
    fi
    address=$(say "$found" | sed -n '1s/ .*//p')
    [ "$port" = "$DEFAULT_PORT" ] || address=${address:-<address>}:$port
    say "Connect on the Controller, for example with: alr connect ${address:-<address>}"
}

main() {
    kit_folder=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd) || stop "The folder of the Setup Kit cannot be read."
    read_options "$@"
    check_system
    become_root "$@"
    if [ "$remove" = yes ]; then
        remove_all
        return
    fi
    old_port=$(old_setting port)
    is_port "$old_port" || old_port=''
    port=${port:-${old_port:-$DEFAULT_PORT}}
    select_user
    install_program
    prepare_state
    set_password
    write_unit
    start_service
    open_firewall
    test_service
}

main "$@"
