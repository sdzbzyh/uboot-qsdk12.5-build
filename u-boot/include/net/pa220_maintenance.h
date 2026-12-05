/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __PA220_MAINTENANCE_H__
#define __PA220_MAINTENANCE_H__

/*
 * Experimental single-threaded CLI scheduling, not a general Ethernet/POW
 * ownership lock.  Admission checks serial routes and known busy callbacks;
 * it cannot prove all hardware or asynchronous consumers are absent.  Calls
 * must be serialized, non-interrupt, and console routes unchanged while active.
 * begin/end suspend and resume around commands, nesting at the outermost level.
 * A successful begin must be paired with end; failed cleanup blocks commands
 * except diagnostics. Pause drops TCP connections and lease state.  Explicit
 * CLI start retries a fully rolled-back failure; uncertain cleanup stays latched
 * and requires reboot.  See the P4-7 work status before any device testing.
 */
enum pa220_maintenance_status {
	PA220_MAINTENANCE_OFF = 0,
	PA220_MAINTENANCE_RUNNING,
	PA220_MAINTENANCE_PAUSED,
	PA220_MAINTENANCE_FAILED
};

int pa220_maintenance_enable(void);
int pa220_maintenance_disable(void);
int pa220_maintenance_command_begin(void);
int pa220_maintenance_command_end(void);
/* v33: services every queued frame (bounded); returns how many. */
int pa220_maintenance_poll(void);
void pa220_maintenance_enter_cli(void);
int pa220_maintenance_in_cli(void);
/* PA-220-only OCTEON receive: one no-wait work item; negative on mismatch. */
int pa220_octeon_mgt_rx(void);
enum pa220_maintenance_status pa220_maintenance_status(void);

#endif
