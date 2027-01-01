/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "bt_codec_observe.h"
#include <assert.h>
#include <string.h>

/* Synthetic BlueALSA responses. An advertised codec or a different peer
 * cannot confirm the active stream, even if LDAC was requested. */
#define INFO "PCM=/org/bluealsa/hci0/dev_12_34_56_78_90_AB/a2dpsrc/sink\n" \
    "Device: /org/bluez/hci0/dev_12_34_56_78_90_AB\nTransport: A2DP-source\n" \
    "Mode: sink\nFormat: S32_LE\nChannels: 2\nSampling: 96000 Hz\nSequence: 17\n" \
    "Available codecs: SBC AAC LDAC\n"
int main(void){
    const char *mac="12:34:56:78:90:AB";
    const char *ldac=INFO "Selected codec: LDAC\n";
    const char *sbc=INFO "Selected codec: SBC\n";
    bc_snapshot s;
    assert(bc_parse(INFO,strlen(INFO),mac,&s)==BC_MISSING);
    assert(bc_parse(sbc,strlen(sbc),mac,&s)==BC_OK && s.codec==BC_CODEC_SBC);
    assert(bc_parse(ldac,strlen(ldac),"12:34:56:78:90:CD",&s)==BC_MISMATCH);
    assert(bc_parse(ldac,strlen(ldac),mac,&s)==BC_OK && s.codec==BC_CODEC_LDAC);
    return 0;
}
