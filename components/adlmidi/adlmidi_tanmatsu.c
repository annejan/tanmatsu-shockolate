// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// With ADLMIDI_BANKS, only some banks are embedded, and they are numbered
// from 0 in the order of the list. Games and ports keep asking for banks by
// libADLMIDI's own numbers, so adl_setBank() maps those to the embedded set
// (linked with -Wl,--wrap=adl_setBank).

#include "adlmidi.h"
#include "adlmidi_bank_map.h"
#include "esp_log.h"

int __real_adl_setBank(struct ADL_MIDIPlayer* device, int bank);

int __wrap_adl_setBank(struct ADL_MIDIPlayer* device, int bank)
{
    int embedded = -1;
    if (bank >= 0 && bank < ADLMIDI_TANMATSU_FULL_BANK_COUNT) {
        embedded = adlmidi_tanmatsu_bank_map[bank];
    }
    if (embedded < 0) {
        ESP_LOGE("adlmidi", "Bank %d is not embedded: add it to ADLMIDI_BANKS", bank);
        return -1;
    }
    return __real_adl_setBank(device, embedded);
}
