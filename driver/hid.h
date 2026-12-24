/* hid.h: find buttons / X / Y / wheel inside a mouse HID report descriptor */
typedef struct { USHORT off; UCHAR size; } FIELD;          /* in bits; size 0 = absent */
typedef struct { UCHAR id; USHORT len; FIELD btn, x, y, wheel; } MOUSEMAP;  /* len: report bytes */

static void HidParseMouse(const UCHAR *d, ULONG len, MOUSEMAP *m)
{
    ULONG i = 0, k, n, val, page = 0, size = 0, count = 0, id = 0;
    ULONG usage[16], nu = 0, umin = 0;
    USHORT pos[8];                      /* bit position per report id 0..7 */

    RtlZeroMemory(m, sizeof(*m));
    RtlZeroMemory(pos, sizeof(pos));
    while (i < len) {
        UCHAR p = d[i++];
        if (p == 0xFE) { if (i >= len) break; i += 2u + d[i]; continue; }
        n = p & 3; if (n == 3) n = 4;
        if (i + n > len) break;
        for (val = 0, k = 0; k < n; k++) val |= (ULONG)d[i + k] << (8 * k);
        i += n;
        switch (p & 0xFC) {
        case 0x04: page = val; break;
        case 0x74: size = val; break;
        case 0x94: count = val; break;
        case 0x84: id = val; break;
        case 0x08: if (nu < 16) usage[nu++] = val; break;
        case 0x18: umin = val; break;
        case 0x80:                                          /* Input item */
            if (id < 8 && size <= 32 && count <= 64) {
                for (k = 0; k < count && !(val & 1); k++) {
                    ULONG off = pos[id] + k * size;
                    ULONG u = nu ? usage[k < nu ? k : nu - 1] : umin + k;
                    FIELD *f = NULL;
                    if (page == 9 && size == 1 && k == 0) {
                        if (!m->btn.size) { m->btn.off = (USHORT)off; m->btn.size = (UCHAR)(count > 8 ? 8 : count); m->id = (UCHAR)id; }
                    } else if (page == 1 && u == 0x30 && (val & 4)) f = &m->x;   /* relative only */
                    else if (page == 1 && u == 0x31 && (val & 4)) f = &m->y;
                    else if (page == 1 && u == 0x38) f = &m->wheel;
                    if (f && !f->size) { f->off = (USHORT)off; f->size = (UCHAR)size; m->id = (UCHAR)id; }
                }
                pos[id] = (USHORT)(pos[id] + size * count);
            }
            nu = 0; umin = 0;
            break;
        case 0x90: case 0xA0: case 0xB0: case 0xC0:         /* other main items */
            nu = 0; umin = 0;
            break;
        }
    }
    if (m->x.size && m->id < 8) m->len = (USHORT)((pos[m->id] + 7) / 8 + (m->id ? 1 : 0));
}

static LONG HidGet(const UCHAR *r, ULONG len, FIELD f, BOOLEAN sign)
{
    ULONG i, v = 0;
    if (!f.size || f.size > 31 || (ULONG)f.off + f.size > len * 8) return 0;
    for (i = 0; i < f.size; i++)
        v |= (ULONG)((r[(f.off + i) / 8] >> ((f.off + i) % 8)) & 1) << i;
    if (sign && (v >> (f.size - 1))) v |= ~0u << f.size;
    return (LONG)v;
}
