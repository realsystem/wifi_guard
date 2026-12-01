#pragma once
// Reads configuration commands (GET, SET <key> <value>, SAVE, RESET, REBOOT; see config_cmd.h) from the USB
// serial port and answers with "config_response" messages. SET edits a pending copy, SAVE writes it to flash, and
// the new values apply after REBOOT: the radio tasks read the active configuration while they run, so it is never
// changed under them. Input only; nothing here touches a radio.

#include "config_manager.h"

// `active` is the configuration the running tasks use (read only here).
void serial_commands_start(const wg_config_t *active);
