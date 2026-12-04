// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>

/** Initialize physical IEEE I/O bookkeeping for firmware startup or a host fixture. */
void ieee_io_init(void);
/**
 * Park physical VIA/PIA2 IEEE outputs after peripheral reset with the CPU halted.
 * Non-IEEE VIA directions remain at reset defaults until guest DDRB writes sync.
 * PIA1 CA2 (EOI_OUT) remains connected to the external connector.
 */
void ieee_io_park_after_reset(void);
/** Retire external sessions and park IEEE outputs with the CPU halted, without reset. */
void ieee_io_park_for_mount(void);
/** Apply snooped non-IEEE VIA DDRB bits while halted, keeping ATN/NRFD as inputs. */
void ieee_io_sync_parked_via_ddrb(void);
/** Restore physical PIA2/VIA from guest shadows while halted after the last eject. */
void ieee_io_restore_unmounted(void);
/** Reconcile physical I/O before menu resume, given virtual-drive presence at suspend. */
void ieee_io_resume(bool was_enabled);
/** Lazily synchronize non-IEEE VIA directions. Call only in guest operation mode. */
void ieee_io_task(void);
