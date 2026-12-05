/* SPDX-License-Identifier: GPL-3.0-only */
/* The editor's song deck (protocol v14): included by editor.c (ed_b writes the reply) */
/* ---- v14: SPK (web/EDITOR_PROTOCOL.md "v14").
 *   81 SPK  (no arguments)  -> has, alt, r48, play, fill (2 x 7 bits), packets (4 x 7 bits),
 *                              bad, drops, underruns, starts (2 x 7 bits each, held at 16383)
 *   has: the firmware has the USB audio output (usb.c FELUCCA_UAC_OUT); alt: the host plays into it;
 *   r48: at 48 kHz; play: the render reads the ring; fill: the frames in it now */
#define ED_SPK 81u

UI_SMALL static void ed_b14(uint32_t v)
{
    v = v > 16383u ? 16383u : v;
    ed_b(v & 127u);
    ed_b(v >> 7);
}

UI_SMALL static void ed_spk(void)
{
#if FELUCCA_UAC_OUT
    uint32_t p = spk.pkts;
    ed_b(1);
    ed_b(spk.alt);
    ed_b(spk.r48);
    ed_b(spk.play);
    ed_b14(spk_w - spk_r);
    ed_b(p & 127u);
    ed_b((p >> 7) & 127u);
    ed_b((p >> 14) & 127u);
    ed_b((p >> 21) & 127u);
    ed_b14(spk.bad);
    ed_b14(spk.drops);
    ed_b14(spk.unders);
    ed_b14(spk.starts);
#else
    ed_b(0);
#endif
}
