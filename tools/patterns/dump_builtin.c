/* SPDX-License-Identifier: MPL-2.0 */
/* Prints Breakage's built-in patterns as JSON (tools/breakage_patterns.py export): the app's own headers are the
 * source, so the bank tool never keeps a copy of them. Built and run on the Mac by the tool. */
#include <stdio.h>
#include <stdint.h>
#include "../../shared/bass.h"
#include "../../app/bass_data.h"
#include "../../shared/stab.h"
#include "../../app/break_vars.h"
#include "../../app/stab_data.h"
#include "../../shared/jfx.h"
#include "../../app/sfx_data.h"


static void str(const char *s) { putchar('"'); for (; *s; s++) { if (*s == '"' || *s == '\\') putchar('\\'); putchar(*s); } putchar('"'); }

int main(void)
{
    unsigned l, v, i, o;
    printf("{\"chords\": [");
    for (i = 0; i < STAB_NCHORDS; i++) {
        printf("%s{\"name\": ", i ? ", " : ""); str(STAB_CHORD[i].name); printf(", \"st\": [");
        for (v = 0; v < STAB_CHORD[i].n; v++) printf("%s%d", v ? ", " : "", STAB_CHORD[i].st[v]);
        printf("]}");
    }
    printf("],\n \"bass_sounds\": [");
    for (i = 0; i < BASS_SOUNDS; i++) { printf("%s", i ? ", " : ""); str(BASS_SOUND_NAME[i]); }
    printf("],\n \"bass\": {");
    for (l = 0; l < BASS_LINES; l++) {
        printf("%s\n  \"%u\": {\"name\": ", l ? "," : "", l + 1); str(BASS_LINE_NAME[l]);
        printf(", \"sound\": "); str(BASS_SOUND_NAME[BASS_LINE_SOUND[l]]);
        printf(", \"variant_names\": [");
        for (v = 0; v < 11; v++) { printf("%s", v ? ", " : ""); str(BASS_VAR_NAME[l][v]); }
        printf("], \"variants\": [");
        for (v = 0; v < 12; v++) {
            const bass_note_t *n = &BASS_PAT[BASS_OFF[l][v]];
            printf("%s[", v ? ", " : "");
            for (i = 0; i < BASS_N[l][v]; i++) printf("%s[%u, %u, %u]", i ? ", " : "", n[i].step, n[i].len, n[i].note);
            printf("]");
        }
        printf("]}");
    }
    printf("},\n \"breaks\": {");
    for (l = 0; l < 16; l++) {
        printf("%s\n  \"%u\": {\"vars\": [", l ? "," : "", l + 1);
        for (v = 0; v < 11; v++) {
            printf("%s{\"name\": ", v ? ", " : ""); str(KVAR_NAME[l][v]); printf(", \"order\": [");
            for (i = 0; i < 16; i++) printf("%s%u", i ? ", " : "", KORDER[l][v][i]);
            printf("]}");
        }
        printf("]}");
    }
    printf("},\n \"pads\": {");
    for (l = 0, o = 0; l < STAB_PATS; o += STAB_PAT_N[l++]) {
        printf("%s\n  \"%u\": {\"name\": ", l ? "," : "", l + 1); str(STAB_PAT_NAME[l]); printf(", \"events\": [");
        for (i = 0; i < STAB_PAT_N[l]; i++) {
            const stab_ev_t *e = &STAB_PAT[o + i];
            printf("%s[%u, %u, %d, ", i ? ", " : "", e->step, e->len, e->root); str(STAB_CHORD[e->chord].name);
            printf(", %u]", e->vel);
        }
        printf("]}");
    }
    printf("},\n \"sfx\": {");
    for (l = 0, o = 0; l < SFX_N; o += SFX_PAT_N[l++]) {
        printf("%s\n  \"%u\": {\"name\": ", l ? "," : "", l + 1); str(SFX_NAME[l]); printf(", \"events\": [");
        for (i = 0; i < SFX_PAT_N[l]; i++) {
            const jfx_ev_t *e = &SFX_PAT[o + i];
            printf("%s[%u, %u, %d, %u]", i ? ", " : "", e->step, e->len, e->note, e->vel);
        }
        printf("]}");
    }
    printf("}}\n");
    return 0;
}
