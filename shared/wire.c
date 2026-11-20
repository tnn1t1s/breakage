/* SPDX-License-Identifier: MPL-2.0 */
/* wire: an app's commands from the Mac over USB, and its answers (tools/fm1_wire.py), shared by every app here.
 * Commands: F0 7D 57 <cmd> [data] F7 (the app's app_sysex takes them). Answers: lines F0 7D 57 10 <text> F7, then
 * F0 7D 57 11 F7. Include once, in the app's unity build, after the platform. */
#define WIRE_HDR0 0x7Du
#define WIRE_HDR1 0x57u

static void wire_send(uint8_t code, const char *s)
{
    uint8_t m[100];
    uint32_t n = 0;
    m[n++] = 0xF0; m[n++] = WIRE_HDR0; m[n++] = WIRE_HDR1; m[n++] = code;
    while (s && *s && n < sizeof m - 2u)
        m[n++] = (uint8_t)*s++ & 0x7Fu;
    m[n++] = 0xF7;
    plat_sysex_send(m, n);
}
static void wire_line(const char *s) { wire_send(0x10, s); }
static void wire_end(void) { wire_send(0x11, 0); }
static int wire_ours(const uint8_t *p, uint32_t n) { return n >= 3u && p[0] == WIRE_HDR0 && p[1] == WIRE_HDR1; }
