#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>
#
# The launch-time queue lives exactly as long as the setting that asked for it. A port under
# an ETF queue drops every frame without a launch time, so one left behind by `etf` 1 -> 0,
# by a stop or by a disabled service silences the port until a reboot.
#
# The init script itself is run, with the router's own functions replaced by small ones and
# `tc` by a table of one root queue per device. `lo` stands for the port: the script looks
# for the device under /sys.
#
# usage: etf_queue.sh <openwrt/files/reac-repacer.init>
set -u
INIT="${1:?usage: $0 reac-repacer.init}"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

config_load() { :; }
config_get() { eval "$1=\"\${CFG_$3:-${4-}}\""; }
config_get_bool() { config_get "$@"; }
config_list_foreach() { local cb="$3" v; for v in $CFG_port; do "$cb" "$v"; done; }
procd_open_instance() { :; }; procd_set_param() { :; }; procd_close_instance() { :; }
modprobe() { :; }; logger() { :; }
tc() {   # one root queue per device, kept as a file; `offload` is refused as most ports do
	local verb="$2" dev="$4"
	case "$verb" in
	show) [ -f "$T/$dev" ] && echo "qdisc $(cat "$T/$dev") 8001: root refcnt 2" || echo "qdisc noqueue 0: root refcnt 2";;
	del)  rm "$T/$dev" 2>/dev/null;;
	add)  case "$*" in *offload*) return 2;; esac; echo "$6" > "$T/$dev";;
	esac
}
. "$INIT"
ETF_PORTS="$T/ports"
root() { cat "$T/lo" 2>/dev/null || echo none; }

FAIL=0
want() { [ "$(root)" = "$2" ] || { echo "FAIL: $1: the root queue of the port is $(root), not $2"; FAIL=1; }; }

CFG_wait_iface=lo; CFG_port="reactap.11:lo:200"; CFG_enabled=1
CFG_etf=1; start_service;   want "etf on" etf
CFG_etf=0; start_service;   want "etf turned off on a running service" none
CFG_etf=1; start_service; stop_service; want "a stop" none
CFG_etf=1; start_service; CFG_enabled=0; start_service; want "a disabled service" none
CFG_enabled=1; CFG_etf=1; start_service; CFG_port="reactap.12:gone0"; start_service
want "a port taken out of the list" none
CFG_port="reactap.11:lo"; start_service; echo fq_codel > "$T/lo"; stop_service
want "a queue somebody else put in its place" fq_codel
[ "$FAIL" = 0 ] && echo "PASS: the launch-time queue goes with its setting and with the service"
exit $FAIL
