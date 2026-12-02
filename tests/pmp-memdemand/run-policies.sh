#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Cycle apple-cpu-memvote's policies (policies.conf) over a set of workloads
# and record, per run: the workload's own result, SMC total system power
# (macsmc_hwmon, 10 Hz), the driver's vote_stats and the interconnect
# summary. docs/pmp-memdemand.md explains the policies; README.md here, the
# procedure. Run as root on an M1 Pro/Max with the PMP running, on AC power
# with a fixed backlight and nothing else busy.
#
#   run-policies.sh [-o outdir] [-r rounds] [-d seconds] [-s settle]
#                   [-p policies.conf] [-w workload,workload,...] [-P policy,...]
#
# Workloads: idle stream1 stream1e stream10 sha256x10 bursts migrate matvec
# matvec1 pipe (default: all). Rounds alternate the policy order (forward,
# backward, ...) so drift does not favour one policy. The parameters in
# force before the run are restored at the end.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
out=results/$(date -u +%Y%m%d-%H%M%S)
rounds=2 dur=30 settle=10 conf=$here/policies.conf
workloads="idle stream1 stream1e stream10 sha256x10 bursts migrate matvec matvec1 pipe"
only=""
while getopts "o:r:d:s:p:w:P:" o; do
	case $o in
	o) out=$OPTARG ;;
	r) rounds=$OPTARG ;;
	d) dur=$OPTARG ;;
	s) settle=$OPTARG ;;
	p) conf=$OPTARG ;;
	w) workloads=${OPTARG//,/ } ;;
	P) only=${OPTARG//,/ } ;;
	*) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 2 ;;
	esac
done

P=/sys/module/apple_cpu_memvote/parameters
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
[ -d $P ] || { echo "apple_cpu_memvote is not loaded" >&2; exit 1; }
stats=""
for f in /sys/bus/platform/drivers/apple-cpu-memvote/*/vote_stats; do
	[ -e "$f" ] && stats=$f && break
done
[ -n "$stats" ] || { echo "no vote_stats: kernel without the 0054+ patches?" >&2; exit 1; }
grep -q " pmp 1 " "$stats" || { echo "the PMP is not running (vote_stats: pmp 0)" >&2; exit 1; }

# SMC total system power, in microwatts
pwr=""
for h in /sys/class/hwmon/hwmon*; do
	[ "$(cat "$h/name" 2>/dev/null)" = macsmc_hwmon ] || continue
	for l in "$h"/power*_label; do
		[ "$(cat "$l")" = "Total System Power" ] && pwr=${l%_label}_input
	done
done
[ -n "$pwr" ] || echo "warning: no macsmc_hwmon Total System Power; power not recorded" >&2

# Topology: the CPUs of each cluster, a P-cluster CPU, an E-cluster CPU
declare -A cl_cpus cl_cap
for c in /sys/devices/system/cpu/cpu[0-9]*; do
	n=${c##*cpu}
	id=$(cat "$c/topology/cluster_id")
	cl_cpus[$id]="${cl_cpus[$id]:+${cl_cpus[$id]},}$n"
	cl_cap[$id]=$(cat "$c/cpu_capacity" 2>/dev/null || echo 0)
done
pcl="" ecl="" onepercl=""
for id in $(printf '%s\n' "${!cl_cpus[@]}" | sort -n); do
	first=${cl_cpus[$id]%%,*}
	onepercl="${onepercl:+$onepercl,}$first"
	if [ -z "$pcl" ] || [ "${cl_cap[$id]}" -gt "${cl_cap[$pcl]}" ]; then pcl=$id; fi
	if [ -z "$ecl" ] || [ "${cl_cap[$id]}" -lt "${cl_cap[$ecl]}" ]; then ecl=$id; fi
done
pcpu=${cl_cpus[$pcl]%%,*}
ecpu=${cl_cpus[$ecl]%%,*}
ncpu=$(nproc)

make -s -C "$here/workloads"
W=$here/workloads
mkdir -p "$out"
{
	echo "date $(date -u +%FT%TZ)"
	echo "kernel $(uname -r)"
	echo "clusters $(for id in "${!cl_cpus[@]}"; do printf '%s:%s ' "$id" "${cl_cpus[$id]}"; done)"
	echo "pcpu $pcpu ecpu $ecpu onepercluster $onepercl"
	echo "rounds $rounds dur $dur settle $settle"
	for f in "$P"/*; do printf '%s=%s\n' "${f##*/}" "$(cat "$f" 2>/dev/null)"; done
} > "$out/setup.txt"

# Restore the parameters at the end
names="mode hint em em_model freq_map hint_kbps period_ms hold_ms busy_pct freq_pct mpkc min_cpus bw_kbps tick_kcyc min_interval_us task_tau_kcyc em_power em_interval_ms e_hold_ms e_delay_us auto_e_hold"
declare -A saved
for k in $names; do [ -r "$P/$k" ] && saved[$k]=$(cat "$P/$k"); done
restore() {
	for k in "${!saved[@]}"; do echo "${saved[$k]}" > "$P/$k" 2>/dev/null || true; done
	echo clear > $P/hint_cgroups 2>/dev/null || true
}
trap restore EXIT

setp() { # name value
	if [ -w "$P/$1" ]; then echo "$2" > "$P/$1"; else echo "warning: no parameter $1" >&2; fi
}

apply_policy() { # params...
	setp em 0; setp hint 0; setp em_model static; setp freq_map ""
	if [ -w "$P/auto_e_hold" ]; then setp auto_e_hold 0; fi
	echo clear > $P/hint_cgroups
	setp mode auto
	for kv in "$@"; do
		[ "$kv" = hinted ] && continue
		setp "${kv%%=*}" "${kv#*=}"
	done
}

sampler() { # file
	[ -n "$pwr" ] || return 0
	while :; do
		echo "$EPOCHREALTIME $(cat "$pwr")"
		sleep 0.1
	done > "$1"
}

run_workload() { # name hintwrap
	local w=$1 h=$2
	case $w in
	idle)      sleep "$dur" ;;
	stream1)   $h "$W/stream" -t 1 -c "$pcpu" -d "$dur" ;;
	stream1e)  $h "$W/stream" -t 1 -c "$ecpu" -d "$dur" ;;
	stream10)  $h "$W/stream" -t "$ncpu" -d "$dur" ;;
	sha256x10) openssl speed -seconds "$dur" -multi "$ncpu" sha256 2>&1 | tail -n 3 ;;
	bursts)    $h "$W/membursts" -b 5 -g 50 -w 1 -c "$pcpu" -d "$dur" ;;
	migrate)   $h "$W/migrate" -c "$onepercl" -p 50 -w 2 -d "$dur" ;;
	matvec)    $h "$W/matvec" -t "$ncpu" -f f16 -d "$dur" ;;
	matvec1)   $h "$W/matvec" -t 1 -f f16 -c "$pcpu" -d "$dur" ;;
	pipe)
		if command -v perf >/dev/null; then
			taskset -c "$pcpu" perf bench sched pipe -l 500000
		else
			"$W/pipebench" -l 500000 -c "$pcpu,$pcpu"
		fi ;;
	*) echo "unknown workload $w" >&2; return 1 ;;
	esac
}

mapfile -t policies < <(grep -v '^[[:space:]]*\(#\|$\)' "$conf")
for ((r = 1; r <= rounds; r++)); do
	order=("${policies[@]}")
	if ((r % 2 == 0)); then
		order=()
		for ((i = ${#policies[@]} - 1; i >= 0; i--)); do order+=("${policies[$i]}"); done
	fi
	for line in "${order[@]}"; do
		read -r -a f <<< "$line"
		name=${f[0]}
		if [ -n "$only" ] && [[ " $only " != *" $name "* ]]; then continue; fi
		apply_policy "${f[@]:1}"
		hw=""
		[[ " ${f[*]:1} " == *" hinted "* ]] && hw="$here/memvote-hint --"
		sleep "$settle"
		for w in $workloads; do
			d=$out/$name/r$r
			mkdir -p "$d"
			h=""
			case $w in idle|sha256x10|pipe) ;; *) h=$hw ;; esac
			echo "round $r policy $name workload $w"
			echo 1 > "${stats%/*}/vote_stats_reset"
			sampler "$d/$w.power" &
			sp=$!
			t0=$EPOCHREALTIME
			run_workload "$w" "$h" > "$d/$w.out" 2>&1 || echo "failed: $w" >> "$d/$w.out"
			t1=$EPOCHREALTIME
			kill "$sp" 2>/dev/null || true
			wait "$sp" 2>/dev/null || true
			{
				echo "policy $name round $r workload $w start $t0 end $t1"
				cat "$stats"
				for k in mode hint em em_model freq_map; do echo "param $k=$(cat $P/$k)"; done
			} > "$d/$w.stats"
			cat /sys/kernel/debug/interconnect/interconnect_summary > "$d/$w.icc" 2>/dev/null || true
			sleep 5
		done
	done
done
echo "results in $out; summary: python3 $here/summarize.py $out"
