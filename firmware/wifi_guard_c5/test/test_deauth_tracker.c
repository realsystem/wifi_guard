// Host tests for the deauth/disassoc counter. Synthetic addresses only.
#include <stdio.h>
#include <string.h>
#include "deauth_tracker.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static const uint8_t AP[6] = {2, 0, 0, 0, 0, 1};
static const uint8_t C1[6] = {2, 0, 0, 0, 0, 2};
static const uint8_t BC[6] = {255, 255, 255, 255, 255, 255};

int main(void)
{
    wg_deauth_entry_t out[WG_DEAUTH_MAX];
    uint32_t ov = 99;

    // empty drain
    CHECK(wg_deauth_drain(out, WG_DEAUTH_MAX, &ov) == 0);
    CHECK(ov == 0);

    // same pair counts up, last reason/channel win
    CHECK(wg_deauth_record(AP, C1, AP, false, false, 7, 36));
    CHECK(wg_deauth_record(AP, C1, AP, false, false, 3, 40));
    CHECK(wg_deauth_record(AP, C1, AP, false, false, 3, 40));
    size_t n = wg_deauth_drain(out, WG_DEAUTH_MAX, &ov);
    CHECK(n == 1);
    CHECK(out[0].count == 3 && out[0].reason == 3 && out[0].channel == 40);
    CHECK(ov == 0);

    // drain clears
    CHECK(wg_deauth_drain(out, WG_DEAUTH_MAX, &ov) == 0);

    // kind, protection and receiver separate entries
    wg_deauth_record(AP, C1, AP, false, false, 1, 1);
    wg_deauth_record(AP, C1, AP, true, false, 1, 1);    // disassoc
    wg_deauth_record(AP, C1, AP, false, true, 1, 1);    // protected
    wg_deauth_record(AP, BC, AP, false, false, 1, 1);   // broadcast
    n = wg_deauth_drain(out, WG_DEAUTH_MAX, &ov);
    CHECK(n == 4);
    CHECK(ov == 0);

    // flood from many forged senders: table fills, the rest only counts
    uint8_t s[6] = {2, 0, 0, 0, 1, 0};
    for (int i = 0; i < 100; i++) {
        s[5] = (uint8_t)i;
        wg_deauth_record(s, C1, AP, false, false, 1, 6);
    }
    n = wg_deauth_drain(out, WG_DEAUTH_MAX, &ov);
    CHECK(n == WG_DEAUTH_MAX);
    CHECK(ov == 100 - WG_DEAUTH_MAX);

    // a small output buffer never overruns; the frames that did not fit are counted
    for (int i = 0; i < 5; i++) {
        s[5] = (uint8_t)i;
        wg_deauth_record(s, C1, AP, false, false, 1, 6);
    }
    n = wg_deauth_drain(out, 2, &ov);
    CHECK(n == 2);
    CHECK(ov == 3);

    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
