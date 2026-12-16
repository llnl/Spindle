#!/usr/bin/env bash

# Usage:
#   ./run_startup_fault_tests.sh [--launcher=serial|flux|slurm|slurm-plugin]
#                                [--nodes=N] [--cases=LIST] [--session]
#                                [--flux-plugin]
#
#   --launcher:   specify launcher to use (default TEST_RESOURCE_MANAGER)
#   --nodes=N:    run on N nodes (required for launchers other than serial)
#   --cases=list: list of tests to run (default all)
#   --session:    run session tests instead of standard tests (requires flux)
#   --flux-plugin: run Flux plugin fault tests instead of standard tests (requires flux)
#
# Injects startup faults into the Spindle servers and checks that startup
# ends with a nonzero status within a deadline instead of hanging, and that
# the error message lists the failed server(s).

set -u

LAUNCHER="TEST_RESOURCE_MANAGER"
NODES=""
CASES=""
SESSION=0
PLUGIN=0
SPINDLE="${SPINDLE:-SPINDLE_EXEC}"
SPINDLE_RC="${SPINDLE_RC:-SPINDLE_RC_PATH}"
TESTDIR="${TESTDIR:-TEST_RUN_DIR}"

# Tests set TIMELIMIT as COBO_CONNECT_TIMELIMIT (limit on each server startup wait)
TIMELIMIT="${STARTUP_FAULT_TIMELIMIT:-20}"
# Tests set READY_WAIT as SPINDLE_READY_TIMELIMIT (how long client waits for ready file)
READY_WAIT=$((4 * TIMELIMIT))

# How long to keep checking that servers and clients have exited after the launcher returns
LEFTOVER_WAIT=$((READY_WAIT + 5))

# Port range to search for leftover listeners
PORT_LO="${SPINDLE_TEST_PORT_LO:-21940}"
PORT_HI="${SPINDLE_TEST_PORT_HI:-22189}"

# A failed startup should print an error beginning with one of the listed prefixes,
# followed by an error reason
STARTUP_ERROR_RE='(Spindle startup failed|spindleInitFE error): [^[:space:]]'

PASSED=0
FAILED=0

die() { echo "ERROR: $*" >&2; exit 1; }
pass() { echo "PASS: $1"; PASSED=$((PASSED + 1)); }
fail() { echo "FAIL: $1"; FAILED=$((FAILED + 1)); }

# Table of test cases to run
#   name:        name of test to run
#   env vars:    env vars to set while running test
#   result:      success if startup should succeed; failure if startup should fail
#   message:     if startup should fail, output should contain this string
# Special values in environment variables and messages:
#   @MID@:       rank 0's first child that has children
#   @MID_HOST@:  the hostname of node @MID@
#   @LAST@:      the last rank
#   @LAST_HOST@: the hostname of the last node
#   @FIRST_HOST@: the hostname of rank 0's node
#   @HALF@:      half the time limit
CASES_TABLE=(
# name              ; environment variables                                                                         ; expected result ; expected message
 'baseline          ;                                                                                               ; success ;'
 'delay-rank-tree   ; SPINDLE_TEST_BE_STALL=@MID@ SPINDLE_TEST_BE_STALL_SECS=@HALF@ SPINDLE_TEST_BE_FAULT_PHASE=tree ; success ;'
 'exit-host-early   ; SPINDLE_TEST_BE_EXIT_HOSTS=@LAST_HOST@                                                        ; failure ; @LAST_HOST@ (rank @LAST@): could not be reached'
 'exit-host-sibling ; SPINDLE_TEST_BE_EXIT_HOSTS=@MID_HOST@                                                         ; failure ; @MID_HOST@ (rank @MID@): could not be reached'
 'exit-rank-tree    ; SPINDLE_TEST_BE_EXIT=@MID@ SPINDLE_TEST_BE_FAULT_PHASE=tree                                   ; failure ; @MID_HOST@ (rank @MID@): exited during startup'
 'stall-rank-tree   ; SPINDLE_TEST_BE_STALL=@MID@ SPINDLE_TEST_BE_FAULT_PHASE=tree                                  ; failure ; @MID_HOST@ (rank @MID@): did not report before timeout'
 'exit-rank-ready   ; SPINDLE_TEST_BE_EXIT=@LAST@ SPINDLE_TEST_BE_FAULT_PHASE=ready                                 ; failure ; did not report ready'
 'stall-rank-ready  ; SPINDLE_TEST_BE_STALL=@LAST@ SPINDLE_TEST_BE_FAULT_PHASE=ready                                ; failure ; did not report ready'
)

# Cases for --flux-plugin: test for faults in the Flux plugin
FLUX_CASES_TABLE=(
# name               ; environment variables                                                                                              ; expected result ; expected message
 'baseline           ;                                                                                                                    ; success ;'
 'kvs-delay-init     ; SPINDLE_TEST_FLUX_STALL=kvs-init SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@ SPINDLE_TEST_FLUX_STALL_SECS=@HALF@           ; success ;'
 'kvs-delay-task     ; SPINDLE_TEST_FLUX_STALL=kvs-task SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@ SPINDLE_TEST_FLUX_STALL_SECS=@HALF@           ; success ;'
 'event-delay-first  ; SPINDLE_TEST_FLUX_STALL=event SPINDLE_TEST_FLUX_HOSTS=@FIRST_HOST@ SPINDLE_TEST_FLUX_STALL_SECS=@HALF@             ; success ;'
 'kvs-fail-init      ; SPINDLE_TEST_FLUX_FAIL=kvs-init SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@                                                ; failure ; Could not get bootstrap args from flux'
 'open-fail          ; SPINDLE_TEST_FLUX_FAIL=open SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@                                                    ; failure ; Could not get bootstrap args from flux'
 'kvs-stall-init     ; SPINDLE_TEST_FLUX_STALL=kvs-init SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@                                               ; failure ; reading Spindle session info from the Flux KVS on @LAST_HOST@'
 'kvs-stall-init-all ; SPINDLE_TEST_FLUX_STALL=kvs-init                                                                                   ; failure ; reading Spindle session info from the Flux KVS on'
 'kvs-stall-task     ; SPINDLE_TEST_FLUX_STALL=kvs-task SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@                                               ; failure ; reading Spindle session info from the Flux KVS on @LAST_HOST@'
 'kvs-stall-exit     ; SPINDLE_TEST_FLUX_STALL=kvs-exit SPINDLE_TEST_FLUX_HOSTS=@FIRST_HOST@                                              ; failure ; reading Spindle session info from the Flux KVS on @FIRST_HOST@'
 'kvs-exit-last      ; SPINDLE_TEST_FLUX_STALL=kvs-exit SPINDLE_TEST_FLUX_HOSTS=@LAST_HOST@                                               ; success ;'
 'event-drop-first   ; SPINDLE_TEST_FLUX_FAIL=event SPINDLE_TEST_FLUX_HOSTS=@FIRST_HOST@                                                  ; failure ; waiting for the shell.init event on @FIRST_HOST@'
 'baseline-end       ;                                                                                                                    ; success ;'
)

trim() { local s="$1"; s="${s#"${s%%[![:space:]]*}"}"; echo "${s%"${s##*[![:space:]]}"}"; }

parse_args() {
   for a in "$@"; do
      case "$a" in
         --launcher=*) LAUNCHER="${a#*=}" ;;
         --nodes=*)    NODES="${a#*=}" ;;
         --cases=*)    CASES="${a#*=}" ;;
         --session)    SESSION=1 ;;
         --flux-plugin) PLUGIN=1 ;;
         --help|-h)    sed -n '3,/^$/s/^# \{0,1\}//p' "$0"; exit 0 ;;
         *) die "unknown argument '$a'" ;;
      esac
   done
   case "$LAUNCHER" in
      serial) NODES=1 ;;
      flux|slurm|slurm-plugin)
         [[ "$NODES" =~ ^[1-9][0-9]*$ ]] || die "--nodes=N required"
         [ "$NODES" -ge 3 ] || die "--nodes must be at least 3 so that node @MID@ has children" ;;
      *) die "unknown launcher '$LAUNCHER'" ;;
   esac
   if (( SESSION )) && [ "$LAUNCHER" != flux ]; then
      die "--session requires --launcher=flux"
   fi
   if (( PLUGIN )) && [ "$LAUNCHER" != flux ]; then
      die "--flux-plugin requires --launcher=flux"
   fi
   if (( PLUGIN )) && (( SESSION )); then
      die "--flux-plugin and --session cannot be combined"
   fi
}

# True if case was explicitly selected or all cases are enabled
selected() { [ -z "$CASES" ] || [[ ",$CASES," == *",$1,"* ]]; }

# True if the exit code indicates the process was killed by timeout
hung() { [ "$1" -eq 124 ] || [ "$1" -eq 137 ]; }

# Run a bash command on every node of the allocation
on_all_nodes() {
   case "$LAUNCHER" in
      serial)             bash -c "$1" ;;
      flux)               flux exec -r all bash -c "$1" ;;
      slurm|slurm-plugin) salloc -N"$NODES" -n"$NODES" srun bash -c "$1" 2>/dev/null ;;
   esac
}

# List the hostnames of the allocation, one per line, in server rank order
hosts_by_rank() {
   case "$LAUNCHER" in
      serial)       hostname ;;
      flux)         flux exec -r all -l hostname | sort -n | cut -d' ' -f2 ;;
      slurm)        on_all_nodes hostname | LC_ALL=C sort ;;
      slurm-plugin) salloc -N"$NODES" -n"$NODES" srun -l hostname 2>/dev/null | sort -n | cut -d' ' -f2 ;;
   esac
}

# Count the distinct servers that are marked as having failed during startup
count_failed_servers() {
   grep -Eo '[^[:space:]]+ \(rank [0-9]+\): ' "$1" | sort -u | wc -l
}

# Count TCP sockets listening on port range
count_listeners() {
   local n=0 local_addr st port
   while read -r _ local_addr _ st _; do
      [ "$st" = 0A ] || continue
      port=$((16#${local_addr##*:}))
      [ "$port" -ge "$1" ] && [ "$port" -le "$2" ] && n=$((n + 1))
   done < <(tail -n +2 /proc/net/tcp; tail -n +2 /proc/net/tcp6 2>/dev/null)
   echo "$n"
}

# Count spindle_bootstrap processes
count_bootstraps() {
   pgrep -c -f "[s]pindle_bootstrap" || true
}

# Count Spindle server processes
count_servers() {
   pgrep -c -x spindle_be || true
}

# True if a Spindle session is published in the Flux KVS
session_published() {
   flux kvs namespace list | grep -qw spindle
}

# True if the session is still published and has a server on every node.
session_alive() {
   local n
   session_published || return 1
   n=$(on_all_nodes "$(declare -f count_servers); count_servers" | sum_lines)
   [ "$n" -eq "$NODES" ]
}

# Sleep after ending session because subsequent session won't start if
# a session exists but is being deleted.
wait_for_session_removal() {
   sleep 3
}

end_session() {
   "$SPINDLE" "--end-session${1:+=$1}" >/dev/null 2>&1
   wait_for_session_removal
}

# Create FIFOs to simulate a client that never connects: make_stale_fifos PID SUFFIX...
make_stale_fifos() {
   local d pid=$1 s
   shift
   find "${TMPDIR:-/tmp}" -maxdepth 4 -type d -name spindle_comm 2>/dev/null |
      while read -r d; do
         for s in "$@"; do mkfifo "$d/fifo-$pid-$s"; done
      done
}

# Sum the numbers read one per line
sum_lines() {
   local line sum=0
   while read -r line || [ -n "$line" ]; do
      [[ "$line" =~ ^[0-9]+$ ]] && sum=$((sum + 10#$line))
   done
   echo "$sum"
}

# Tests should fail within FAIL_WITHIN seconds, and are killed after BOUND
set_time_bounds() {
   FAIL_WITHIN=$((READY_WAIT + 15))
   # The SPANK plugin's task_exit waits an extra 30s for the exit socket
   if [ "$LAUNCHER" = slurm-plugin ]; then
      FAIL_WITHIN=$((FAIL_WITHIN + 30))
   fi
   # After the rank 0 shell fails when shell.init is not received, Flux can take up to 25s to kill the other shells
   if (( PLUGIN )); then
      FAIL_WITHIN=$((FAIL_WITHIN + 40))
   fi
   BOUND=$((FAIL_WITHIN + 60))
}

set_launch_cmd() {
   case "$LAUNCHER" in
      serial)       CMD=("$SPINDLE" --no-mpi -- /bin/true) ;;
      flux)         CMD=(flux run -o userrc="$SPINDLE_RC" -o spindle -N"$NODES" -n"$NODES" -- /bin/true) ;;
      slurm)        CMD=(salloc -N"$NODES" -n"$NODES" "$SPINDLE" -- srun /bin/true) ;;
      slurm-plugin) CMD=(salloc -N"$NODES" -n"$NODES" srun --spindle /bin/true) ;;
   esac
}

substitute() {
   local s="$1"
   s="${s//@MID@/$MID}"
   s="${s//@LAST@/$LAST}"
   s="${s//@HALF@/$((TIMELIMIT / 2))}"
   s="${s//@LAST_HOST@/$LAST_HOST}"
   s="${s//@MID_HOST@/$MID_HOST}"
   s="${s//@FIRST_HOST@/$FIRST_HOST}"
   echo "$s"
}

check_leftovers() {
   local name="$1" listeners bootstraps deadline=$((SECONDS + LEFTOVER_WAIT))
   while :; do
      listeners=$(on_all_nodes "$(declare -f count_listeners); count_listeners $PORT_LO $PORT_HI" | sum_lines)
      bootstraps=$(on_all_nodes "$(declare -f count_bootstraps); count_bootstraps" | sum_lines)
      [ "$listeners" -eq 0 ] && [ "$bootstraps" -eq 0 ] && return 0
      [ $SECONDS -lt $deadline ] || break
      sleep 5
   done
   if [ "$listeners" -ne 0 ]; then
      fail "$name: $listeners server(s) still waiting for a parent"
   else
      fail "$name: $bootstraps spindle_bootstrap process(es) left running"
   fi
   return 1
}

# Clean flux environment after a failure to ensure that nothing
# is left running and the Spindle KVS namespace is removed
cleanup_after_hang() {
   local log="$1" deadline
   [ "$LAUNCHER" = flux ] || return 0
   flux jobs -a -n >"$log.jobs" 2>&1
   flux job eventlog "$(flux job last 2>/dev/null)" >"$log.eventlog" 2>&1
   pkill -9 -x spindle
   flux cancel --all >/dev/null 2>&1
   deadline=$((SECONDS + 60))
   while [ -n "$(flux jobs -no '{id}')" ]; do
      [ $SECONDS -lt $deadline ] || die "jobs still active after cancelling a hung case"
      sleep 2
   done
   on_all_nodes 'pkill -9 -x spindle_be; pkill -9 -f "[s]pindle_bootstrap"; true' >/dev/null 2>&1
   if session_published; then
      flux kvs namespace remove spindle
      wait_for_session_removal
   fi
}

run_case() {
   local name="$1" envs="$2" expect="$3" message="$4" out rc start elapsed
   local check_error=1 check_message=0
   # TODO remove special case once Slurm plugin can write its own message
   [ "$LAUNCHER" = slurm-plugin ] && check_error=0
   # Check error if we expect a message and the launcher is not serial 
   (( check_error )) && [ -n "$message" ] && [ "$LAUNCHER" != serial ] && check_message=1
   local -a case_env
   read -ra case_env <<< "$envs"
   out="$SCRATCH/$name.log"
   start=$SECONDS
   timeout -k 10 "$BOUND" env SPINDLE_TEST_BE_STALL_SECS="$BOUND" \
      SPINDLE_TEST_FLUX_STALL_SECS="$BOUND" "${case_env[@]}" "${CMD[@]}" >"$out" 2>&1
   rc=$?
   elapsed=$((SECONDS - start))
   if hung $rc; then
      fail "$name: hung (killed after ${BOUND}s, log $out)"
      cleanup_after_hang "$out"
   elif [ "$expect" = success ]; then
      if [ $rc -eq 0 ]; then
         pass "$name (${elapsed}s)"
      else
         fail "$name: expected success, got rc=$rc (log $out)"
      fi
   elif [ $rc -eq 0 ]; then
      fail "$name: startup failure unexpectedly returned 0 (log $out)"
   elif [ $elapsed -gt $FAIL_WITHIN ]; then
      fail "$name: failure took ${elapsed}s, longer than limit ${FAIL_WITHIN}s (log $out)"
   elif (( check_error )) && ! grep -Eq "$STARTUP_ERROR_RE" "$out"; then
      fail "$name: no startup error message (log $out)"
   elif (( check_message )) && ! grep -Fq -- "$message" "$out"; then
      fail "$name: expected message '$message' (log $out)"
   elif (( check_message )) && [ "$(count_failed_servers "$out")" -gt 1 ]; then
      fail "$name: more than one server listed as failed but only 1 expected (log $out)"
   elif check_leftovers "$name"; then
      pass "$name (rc=$rc, ${elapsed}s)"
   fi
}

# A session started with a fault injected must fail to start and print MESSAGE:
# session_start_fault NAME MESSAGE VAR=VALUE...
session_start_fault() {
   local name=$1 message=$2 out rc sid
   shift 2
   out="$SCRATCH/$name.log"
   timeout -k 10 "$BOUND" env "$@" "$SPINDLE" --start-session >"$out" 2>"$out.err"
   rc=$?
   if hung $rc; then
      fail "$name: --start-session hung (log $out.err)"
      cleanup_after_hang "$out"
   elif [ $rc -eq 0 ]; then
      sid=$(head -n 1 "$out")
      end_session "$sid"
      fail "$name: --start-session reported success (log $out.err)"
   elif session_published; then
      fail "$name: failed session left published in the Flux KVS"
   elif ! grep -Fq -- "$message" "$out.err"; then
      fail "$name: expected message '$message' (log $out.err)"
   else
      check_leftovers "$name" && pass "$name (rc=$rc)"
   fi
   wait_for_session_removal
}

# Create FIFOs on every node to simulate clients that failed during startup: stale_fifos PID SUFFIX...
stale_fifos() {
   on_all_nodes "$(declare -f make_stale_fifos); make_stale_fifos $*" >/dev/null 2>&1
}

# A successful job which is run in a session must both succeed and leave the session running.
# SETUP is run between starting the session and running the job:
# session_job NAME SETUP...
session_job() {
   local name=$1 out rc sid alive
   shift
   out="$SCRATCH/$name.log"
   sid=$("$SPINDLE" --start-session 2>"$SCRATCH/$name-start.log") || {
      fail "$name: could not start session"; return; }
   "$@"
   timeout -k 10 "$BOUND" "${CMD[@]}" >"$out" 2>&1
   rc=$?
   session_alive; alive=$?
   end_session "$sid"
   if [ $rc -ne 0 ]; then
      fail "$name: rc=$rc (log $out)"
   elif [ $alive -ne 0 ]; then
      fail "$name: session servers did not survive (log $out)"
   else
      pass "$name"
   fi
}

# Run the selected cases of a table: run_table ENTRY...
run_table() {
   local entry name envs expect message
   for entry in "$@"; do
      IFS=';' read -r name envs expect message <<< "$entry"
      name=$(trim "$name"); envs=$(trim "$envs"); expect=$(trim "$expect"); message=$(trim "$message")
      selected "$name" || continue
      run_case "$name" "$(substitute "$envs")" "$expect" "$(substitute "$message")"
   done
}

parse_args "$@"
# A failure in the plugin is reported by the Flux shell
(( PLUGIN )) && STARTUP_ERROR_RE='FATAL: spindle: [^[:space:]]'
set_time_bounds
set_launch_cmd
MID=$((NODES / 2))
LAST=$((NODES - 1))
mapfile -t HOSTS < <(hosts_by_rank)
[ "${#HOSTS[@]}" -eq "$NODES" ] || die "could not determine the allocation's hostnames"
FIRST_HOST="${HOSTS[0]}"
MID_HOST="${HOSTS[MID]}"
LAST_HOST="${HOSTS[LAST]}"
SCRATCH=$(mktemp -d "${TMPDIR:-/tmp}/startup_fault.XXXXXX") || die "can't create scratch dir"
cd "$TESTDIR" || die "can't cd to $TESTDIR"
export COBO_CONNECT_TIMELIMIT="$TIMELIMIT" SPINDLE_READY_TIMELIMIT="$READY_WAIT"

if (( SESSION )); then
   # The server on the last node exits before listening
   selected session-exit-host-early &&
      session_start_fault session-exit-host-early "$LAST_HOST (rank $LAST): could not be reached" \
         SPINDLE_TEST_BE_EXIT_HOSTS="$LAST_HOST"
   # Client died after creating both FIFOs: the server's open of -0 gets ENXIO
   selected session-stale-fifo && session_job session-stale-fifo stale_fifos 999999 0 1
   selected session-stale-fifo1 && session_job session-stale-fifo1 stale_fifos 999998 1
   # Startup time limit should not kill a functional but idle session
   selected session-idle && session_job session-idle sleep $((TIMELIMIT + 10))
elif (( PLUGIN )); then
   # The session cases run first so that the table's last case checks cleanup after all of them
   selected session-kvs-put-fail &&
      session_start_fault session-kvs-put-fail "Internal error while spawning spindle daemons" \
         SPINDLE_TEST_FLUX_FAIL=kvs-put
   selected session-open-fail &&
      session_start_fault session-open-fail "Internal error while initializing spindle" \
         SPINDLE_TEST_FLUX_FAIL=open
   selected session-kvs-put-stall &&
      session_start_fault session-kvs-put-stall "writing Spindle session info to the Flux KVS" \
         SPINDLE_TEST_FLUX_STALL=kvs-put SPINDLE_TEST_FLUX_STALL_SECS="$BOUND"
   run_table "${FLUX_CASES_TABLE[@]}"
else
   run_table "${CASES_TABLE[@]}"
fi

echo "$PASSED passed, $FAILED failed"
[ $FAILED -eq 0 ] && [ $PASSED -gt 0 ]
