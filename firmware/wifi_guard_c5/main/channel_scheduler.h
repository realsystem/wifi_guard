#pragma once
// Wi-Fi processing task: steps the receive-only radio through the channel list, dwelling on each, and
// feeds every captured frame to the pipeline. Only one channel is heard at a time, so frames on the
// other channels are missed during a dwell: this is time-sliced sampling, not full-band capture, and the
// diagnostic messages say how much time each channel actually got.
//
// The channel lists are fixed here: 2.4 GHz 1, 6, 11 and the non-DFS 5 GHz channels allowed in the US
// (36-48, 149-165). DFS channels (52-144) are left out on purpose (default decision, owner-approved).

#include "config_manager.h"

void channel_scheduler_start(const wg_config_t *cfg);
