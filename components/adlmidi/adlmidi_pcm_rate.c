// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// adl_setRunAtPcmRate() reaches only chips that libADLMIDI makes after it:
// OPL3::reset() passes a changed sample rate to the chips that exist, but
// not this setting. Called after adl_setNumChips() (or on a player that has
// its chips), the chips keep running at the OPL3's own 49716 Hz and are
// resampled, which costs as much at 22050 Hz as at 44100 Hz.
//
// The wrapper (linked with -Wl,--wrap=adl_setRunAtPcmRate) makes the chips
// again, by changing the number of chips and back, so the setting works
// whenever it is called.

#include "adlmidi.h"

int __real_adl_setRunAtPcmRate(struct ADL_MIDIPlayer* device, int enabled);

int __wrap_adl_setRunAtPcmRate(struct ADL_MIDIPlayer* device, int enabled)
{
    const int res = __real_adl_setRunAtPcmRate(device, enabled);
    if (res < 0) {
        return res;
    }
    const int chips   = adl_getNumChips(device);
    const int four_op = adl_getNumFourOpsChn(device);  // fewer chips can lower it
    if (chips >= 1) {
        adl_setNumChips(device, chips == 1 ? 2 : 1);
        adl_setNumChips(device, chips);
        adl_setNumFourOpsChn(device, four_op);
    }
    return res;
}
