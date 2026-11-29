/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __PA220_MAINTENANCE_H__
#define __PA220_MAINTENANCE_H__

/*
 * Experimental P4-7 controller, not wired to startup, readline or command
 * dispatch.  It does not acquire or prove exclusive ownership of the legacy
 * Ethernet, UDP, TCP, ARP and timeout state.  No production caller may use it
 * until a separate ownership protocol makes that guarantee, including during
 * startup/cleanup, between polls, and against the foreground Web command.
 * Admission requires serial-only actual console routes and rejects known busy
 * callbacks or pending ARP before net_init(); these observations are neither
 * comprehensive nor a lock.  Calls must be serialized and made from a
 * non-interrupt context, and console routes must remain unchanged while active.
 *
 * enable/disable are idempotent absent failure.  A begin suspends a running
 * service; nested begin/end pairs defer restart until the outermost end.
 * Only a successful begin increases depth and must be paired with an end;
 * a failed begin is not paired.  An unbalanced end is a fault.  The
 * caller must not run a command that could use network state after a failed
 * begin: cleanup may be incomplete.  disable while paused cancels restart;
 * enable while paused defers startup.  Pause discards active connections and
 * lease state, not just polling.  FAILED latches on startup/cleanup/contract
 * failure; no reset or restart API is currently provided.  Cleanup failure can
 * leave the environment or network state changed.  A future integration must
 * provide a safe recovery strategy and must not conceal command return codes.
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
void pa220_maintenance_poll(void);
enum pa220_maintenance_status pa220_maintenance_status(void);

#endif
