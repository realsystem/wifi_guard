#pragma once
// Periodic diagnostic telemetry (Section 5 health_monitor / Section 9 "telemetry" message).
// Phase 1 only reports what Phase 1 has: boot identity, heap and uptime. Frame counts, dropped
// frames, radio status and queue overflow counters are added once those subsystems exist
// (Phase 2+); this module's job is to always have an honest, growing set of fields, never
// placeholder numbers that look real.

#include "config_manager.h"

// Sends one "boot" message (chip model/revision, core count, IDF version, MAC, firmware
// version) and starts the periodic heartbeat task at cfg->heartbeat_seconds, subscribed to the
// Task Watchdog Timer so a hung heartbeat task is caught, not silent.
void health_monitor_start(const wg_config_t *cfg);
