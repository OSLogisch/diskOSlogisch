/* SPDX-License-Identifier: GPL-3.0-or-later */
/* These payloads are covered by the regular signed UI image. */
.section .rodata.diskos_server,"a",@progbits
.balign 4
.global diskos_server_begin, diskos_server_end
diskos_server_begin:
.incbin SERVER_IMAGE
diskos_server_end:
.global diskos_hotspot_begin, diskos_hotspot_end
diskos_hotspot_begin:
.incbin HOTSPOT_SCRIPT
diskos_hotspot_end:
.section .note.GNU-stack,"",@progbits
