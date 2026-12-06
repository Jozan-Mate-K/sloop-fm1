/* SPDX-License-Identifier: GPL-3.0-only */
/* The editor's KNOB MACROS and FX lanes (protocol v13): included by editor.c (ed_b writes the reply) */
/* ---- v13: KMAC, KMAC_POS, FXA (web/EDITOR_PROTOCOL.md "v13").
 *   78 KMAC     track [, k, s, id (127 off), amt + 64]  -> track, 8 x (id (127 off), amt + 64), 4 x pos
 *               (set as EDIT > MACRO does: seq.c kmac_set, a target the track does not take is off)
 *   79 KMAC_POS track, k, pos 0..127                    -> as KMAC (the visualiser's knob: kmac_pos_set)
 *   80 FXA      op (0 get, 1 clear, 2 write), lane (0 the working one, 1..4 section A..D) [, 64 cells]
 *               -> op, lane, rc (0 ok, 1 arguments, 2 an empty section, 3 stop the song first, 4 flash), on, 64 cells.
 *               A cell: an effect 0..26, 126 the flush (FX + REC: effects off), 127 empty (left alone).
 *               A section's lane is written to flash with its project (as SAVE does); the working one goes with
 *               the autosave */
#define ED_KMAC 78u
#define ED_KMAC_POS 79u
#define ED_FXA 80u

UI_SMALL static void ed_kmac_reply(uint32_t t)
{
    uint32_t i, id;
    ed_b(t);
    for (i = 0; i < KM_N * 2u; i++) {
        id = kmac_id[t][i];
        ed_b(id < P_COUNT ? id : 127u);
        ed_b((uint32_t)(kmac_amt[t][i] + 64));
    }
    for (i = 0; i < KM_N; i++)
        ed_b(kmac_pos[t][i] & 127u);
}

UI_SMALL static uint32_t ed_fxa_cell_in(uint32_t c)
{
    return c < PUNCH_NFX ? c : c == 126u ? FXA_CLEAR : FXA_EMPTY;
}
UI_SMALL static uint32_t ed_fxa_cell_out(uint32_t v)
{
    return v < PUNCH_NFX ? v : v == FXA_CLEAR ? 126u : 127u;
}

/* lane l (0 working, 1..4 a section) = cells (FXA_MAX, already decoded): rc as FXA's */
UI_SMALL static uint32_t ed_fxa_write(uint32_t l, const uint8_t *cells)
{
    uint32_t i, on = 0, s;
    for (i = 0; i < FXA_MAX; i++)
        on |= cells[i] != FXA_EMPTY;
    if (!l) {
        fm1_irq_off();                                     /* (the ISR records and replays the working lane) */
        memcpy(fx_live, cells, FXA_MAX);
        fxa.on = (uint8_t)on;
        fxa_reset();
        fm1_irq_on();
        return 0;
    }
    s = l - 1u;
#if FELUCCA_FLASH
    if (ed_flash_busy())
        return 3;
    if (!project_used(s))
        return 2;
    fm1_irq_off();                                         /* (the ISR reads fx_slot when a section starts) */
    memcpy(fx_slot[s], cells, FXA_MAX);
    if (on)
        fxa.slot_on |= (uint8_t)(1u << s);
    else
        fxa.slot_on &= (uint8_t)~(1u << s);
    fm1_irq_on();
    return !flash_ok || st_save_slot(s, &proj_slot[s], sizeof proj_slot[s]) ? 4u : 0u;
#else
    (void)s;
    return 4;
#endif
}

UI_SMALL static int ed_kmac_handle(uint32_t cmd, const uint8_t *a, uint32_t na)   /* 1: one of these (reply built) */
{
    uint32_t i, t, l, rc, on;
    const uint8_t *src;
    if (cmd == ED_KMAC || cmd == ED_KMAC_POS) {
        if (na < 1u || a[0] >= NTRK)
            return 0;                                      /* (no reply, as a short frame elsewhere) */
        t = a[0];
        if (cmd == ED_KMAC && na >= 5u && a[1] < KM_N && a[2] < 2u)
            kmac_set(t, a[1], a[2], a[3] == 127u ? KMAC_OFF : a[3], (int32_t)a[4] - 64);
        if (cmd == ED_KMAC_POS && na >= 3u && a[1] < KM_N)
            kmac_pos_set(t, a[1], a[2]);
        ed_kmac_reply(t);
        return 1;
    }
    if (cmd != ED_FXA)
        return 0;
    l = na >= 2u ? a[1] : 99u;
    rc = na < 2u || a[0] > 2u || l > 4u || (a[0] == 2u && na != 2u + FXA_MAX) ? 1u : 0u;
    if (!rc && a[0]) {
        uint8_t cells[FXA_MAX];
        for (i = 0; i < FXA_MAX; i++)
            cells[i] = (uint8_t)(a[0] == 2u ? ed_fxa_cell_in(a[2 + i]) : FXA_EMPTY);
        rc = ed_fxa_write(l, cells);
    }
    ed_b(na ? a[0] & 127u : 127u);
    ed_b(l & 127u);
    ed_b(rc);
    if (l > 4u)
        l = 0;
    on = !l ? fxa.on : (fxa.slot_on >> (l - 1u)) & 1u;
    src = !l ? fx_live : fx_slot[l - 1u];
    ed_b(on);
    for (i = 0; i < FXA_MAX; i++)
        ed_b(on ? ed_fxa_cell_out(src[i]) : 127u);
    return 1;
}
