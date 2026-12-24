/* rivaotg v13: one USB mouse/keyboard (or a 2-interface combo) on the MSM8917 OTG port.
 * usbehci stays disabled. Input reaches Windows through rivainput.exe.
 * Log: C:\Windows\rivaotg.log   Breadcrumb: Services\rivaotg value Stage */
#ifdef __clang__
#include "kmin.h"             /* zig/clang build: no ARM64 DDK headers there */
#else
#include <ntddk.h>
#include <ntstrsafe.h>
#endif
static void Log(const char *fmt, ...);
#include "input.h"
#include "hid.h"

#define USB_PHYS   0x078DB000ULL   /* MSM8917 USB OTG controller */
#define CAPLENGTH  0x100
#define USBCMD     0x140
#define USBSTS     0x144
#define USBINTR    0x148
#define ASYNCADDR  0x158
#define ULPIVIEW   0x170
#define GENCONFIG  0x09C
#define GENCONFIG2 0x0A0
#define PORTSC     0x184
#define USBMODE    0x1A8
#define PORT_POWER 0x1000u
#define PORT_W1C   0x2Au           /* write-1-to-clear bits: write as 0 */

/* breadcrumb: proves the driver ran even if the log file cannot be written */
static void Mark(PCWSTR name, ULONG value)
{
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"rivaotg", name, REG_DWORD, &value, sizeof(value));
}

static PUCHAR g_base;
static ULONG  g_lines;

static void Log(const char *fmt, ...)
{
    char buf[240];
    size_t len = 0;
    va_list ap;
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\rivaotg.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE f;
    NTSTATUS st;

    if (g_lines >= 200) return;
    g_lines++;
    va_start(ap, fmt);
    RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    RtlStringCbLengthA(buf, sizeof(buf), &len);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&f, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL,
            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, g_lines == 1 ? FILE_SUPERSEDE : FILE_OPEN_IF,
            FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) { Mark(L"LogError", (ULONG)st); return; }
    ZwWriteFile(f, NULL, NULL, NULL, &io, buf, (ULONG)len, NULL, NULL);
    ZwClose(f);
}

static ULONG Rd(ULONG off) { return READ_REGISTER_ULONG((PULONG)(g_base + off)); }
static void Wr(ULONG off, ULONG v) { WRITE_REGISTER_ULONG((PULONG)(g_base + off), v); }

static void Sleep(ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static BOOLEAN Wait(ULONG off, ULONG mask, ULONG want)
{
    ULONG i;
    for (i = 0; i < 200; i++) {
        if ((Rd(off) & mask) == want) return TRUE;
        Sleep(1);
    }
    return FALSE;
}

typedef struct { volatile ULONG link, chr, cap, cur, next, alt, token, buf[5]; } QH;
typedef struct { volatile ULONG next, alt, token, buf[5]; } QTD;

static PUCHAR g_mem;               /* one uncached page for DMA */
static ULONG  g_pa;
static ULONG  g_speed, g_addr, g_mps0 = 8;

#define HEAD  ((QH *)(g_mem + 0x000))
#define XQH   ((QH *)(g_mem + 0x080))
#define TD(i) ((QTD *)(g_mem + 0x100 + (i) * 0x40))
#define PA(o) (g_pa + (ULONG)(o))
#define SETUP (g_mem + 0x300)
#define DATA  (g_mem + 0x400)

static void MakeTd(int i, int next, ULONG pid, ULONG toggle, ULONG len, ULONG off)
{
    QTD *t = TD(i);
    RtlZeroMemory((PVOID)t, sizeof(*t));
    t->next = next < 0 ? 1 : PA(0x100 + next * 0x40);
    t->alt = 1;
    t->token = (toggle << 31) | (len << 16) | 0x8000u /* IOC */ | (3u << 10) | (pid << 8) | 0x80;
    t->buf[0] = PA(off);
}

#define XFER_OK   0
#define XFER_NAK  1                /* nothing to send */
#define XFER_ERR  2                /* endpoint halted or transfer error */

/* run qTDs 0..last on one endpoint */
static int Run(ULONG ep, ULONG mps, int last, ULONG ms, BOOLEAN control)
{
    ULONG i, end;
    int k;

    RtlZeroMemory((PVOID)XQH, sizeof(QH));
    XQH->link = PA(0) | 2;
    XQH->chr = g_addr | (ep << 8) | (g_speed == 1 ? (1u << 12) : g_speed == 2 ? (2u << 12) : 0)
             | (1u << 14) | (mps << 16) | ((control && g_speed != 2) ? (1u << 27) : 0);
    XQH->cap = (1u << 30) | (g_speed == 2 ? 0 : (1u << 23));  /* built-in TT: hub 0, port 1 */
    XQH->next = PA(0x100);
    XQH->alt = 1;
    Wr(USBSTS, Rd(USBSTS) & 0x3F);                 /* clear old status bits */
    Wr(ASYNCADDR, PA(0));
    KeMemoryBarrier();
    Wr(USBCMD, Rd(USBCMD) | 0x20);                 /* async schedule on */
    Wait(USBSTS, 0x8000, 0x8000);
    for (i = 0; i < ms; i++) {
        if ((TD(last)->token & 0x80) == 0) break;
        if (!(Rd(PORTSC) & 1)) break;              /* unplugged */
        if (XQH->token & 0x40) break;              /* halted */
        Sleep(1);
    }
    Wr(USBCMD, Rd(USBCMD) & ~0x20u);
    Wait(USBSTS, 0x8000, 0);
    KeMemoryBarrier();

    /* judge AFTER the schedule stopped, so data that arrived late is not lost */
    if (XQH->token & 0x40) return XFER_ERR;
    end = 0;
    for (k = 0; k <= last; k++) end |= TD(k)->token;
    if (end & 0x40) return XFER_ERR;
    return (TD(last)->token & 0x80) ? XFER_NAK : XFER_OK;
}

/* control transfer on endpoint 0; data lands in DATA, *got = bytes moved */
static BOOLEAN Control(UCHAR type, UCHAR req, USHORT val, USHORT idx, USHORT len, ULONG *got)
{
    BOOLEAN in = (type & 0x80) != 0;
    ULONG left;

    SETUP[0] = type; SETUP[1] = req;
    SETUP[2] = (UCHAR)val; SETUP[3] = (UCHAR)(val >> 8);
    SETUP[4] = (UCHAR)idx; SETUP[5] = (UCHAR)(idx >> 8);
    SETUP[6] = (UCHAR)len; SETUP[7] = (UCHAR)(len >> 8);
    if (got) *got = 0;
    MakeTd(0, 1, 2, 0, 8, 0x300);
    if (!len) {
        MakeTd(1, -1, 1, 1, 0, 0x400);
        return Run(0, g_mps0, 1, 1000, TRUE) == XFER_OK;
    }
    RtlZeroMemory(DATA, len);
    MakeTd(1, 2, in ? 1 : 0, 1, len, 0x400);
    MakeTd(2, -1, in ? 0 : 1, 1, 0, 0x400);
    if (in) TD(1)->alt = PA(0x100 + 2 * 0x40);     /* short answer: go to status */
    if (Run(0, g_mps0, 2, 1000, TRUE) != XFER_OK) return FALSE;
    left = (TD(1)->token >> 16) & 0x7FFF;
    if (got) *got = len - left;
    return TRUE;
}

/* config C, the one that works on this board */
static BOOLEAN Reset(void)
{
    Wr(USBCMD, Rd(USBCMD) & ~1u);
    Wait(USBSTS, 0x1000, 0x1000);
    Wr(USBCMD, 2);                                 /* controller reset */
    if (!Wait(USBCMD, 2, 0)) return FALSE;
    Wr(USBMODE, 0x13);                             /* host */
    Wr(PORTSC, 0x80000000u | PORT_POWER);          /* ULPI PHY, as Linux msm_otg */
    Sleep(100);
    Wr(0x090, 0);                                  /* AHB settings as Linux msm_otg */
    Wr(0x098, 8);
    Wr(GENCONFIG, Rd(GENCONFIG) & ~(1u << 4));     /* Linux ci_hdrc_msm after reset */
    Wr(GENCONFIG2, Rd(GENCONFIG2) & ~(1u << 19));
    Wr(USBINTR, 0);                                /* no interrupts: we poll */
    HEAD->link = PA(0x080) | 2;                    /* head -> work queue -> head */
    HEAD->chr = 1u << 15;
    HEAD->next = 1; HEAD->alt = 1; HEAD->token = 0x40;
    Wr(ASYNCADDR, PA(0));
    Wr(USBCMD, 0x00080001);                        /* run */
    Wr(PORTSC, (Rd(PORTSC) & ~PORT_W1C) | PORT_POWER);
    return Wait(USBSTS, 0x1000, 0);                /* must be running before port reset */
}

static void PortReset(void)
{
    ULONG v;

    Sleep(200);
    v = Rd(PORTSC) & ~(PORT_W1C | 0x4u);
    Wr(PORTSC, v | 0x100);                         /* port reset */
    Sleep(60);
    Wr(PORTSC, Rd(PORTSC) & ~(PORT_W1C | 0x100u));
    Wait(PORTSC, 0x100, 0);
    Sleep(50);
    g_speed = (Rd(PORTSC) >> 26) & 3;              /* 0=full 1=low 2=high */
    g_addr = 0; g_mps0 = 8;
}

#define MAXIN 2
typedef struct {
    UCHAR    iface, kind, ep, errors;     /* kind: 1 keyboard, 2 mouse */
    USHORT   mps, rdlen;
    ULONG    toggle, seen;
    MOUSEMAP map;
} INPUTDEV;

static void HexLog(const UCHAR *p, ULONG n)
{
    ULONG i, k;
    UCHAR b[16];
    for (i = 0; i < n && i < 192; i += 16) {
        for (k = 0; k < 16; k++) b[k] = i + k < n ? p[i + k] : 0;
        Log("  %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\r\n",
            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
            b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    }
}

/* address the device and set up its HID interfaces; returns how many */
static ULONG Enumerate(INPUTDEV *dev)
{
    ULONG i, got, total, count = 0, n = 0;
    INPUTDEV found[4];
    INPUTDEV *cur = NULL;

    if (!Control(0x80, 6, 0x0100, 0, 8, &got) || got < 8 || DATA[1] != 1) return 0;
    g_mps0 = DATA[7];
    if (!Control(0x00, 5, 1, 0, 0, NULL)) return 0;
    Sleep(20);
    g_addr = 1;
    if (!Control(0x80, 6, 0x0200, 0, 255, &total) || total < 9 || DATA[1] != 2) return 0;

    RtlZeroMemory(found, sizeof(found));
    for (i = 0; i + 2 <= total && DATA[i] >= 2 && i + DATA[i] <= total; i += DATA[i]) {
        UCHAR len = DATA[i], type = DATA[i + 1];
        if (type == 4 && len >= 9) {                              /* interface */
            cur = NULL;
            if (DATA[i + 5] == 3 && DATA[i + 3] == 0 && n < 4) {  /* HID, alt 0 */
                cur = &found[n++];
                cur->iface = DATA[i + 2];
                cur->kind = DATA[i + 7];
            }
        } else if (type == 0x21 && len >= 9 && cur) {             /* HID */
            cur->rdlen = (USHORT)(DATA[i + 7] | (DATA[i + 8] << 8));
        } else if (type == 5 && len >= 7 && cur && !cur->ep &&
                   (DATA[i + 2] & 0x80) && (DATA[i + 3] & 3) == 3) {
            cur->ep = DATA[i + 2] & 15;
            cur->mps = DATA[i + 4];
        }
    }
    if (!Control(0x00, 9, 1, 0, 0, NULL)) return 0;

    for (i = 0; i < n && count < MAXIN; i++) {
        INPUTDEV d = found[i];
        if (!d.ep || !d.mps || d.mps > 64) continue;
        if (d.kind == 1) {                                        /* keyboard */
            Control(0x21, 0x0B, 0, d.iface, 0, NULL);             /* boot protocol */
            Control(0x21, 0x0A, 0, d.iface, 0, NULL);             /* report only on change */
        } else {
            ULONG rd = d.rdlen > 1024 ? 1024 : d.rdlen;
            got = 0;
            if (rd && Control(0x81, 6, 0x2200, d.iface, (USHORT)rd, &got) && got) {
                HidParseMouse(DATA, got, &d.map);
                Log("report descriptor, interface %u, %u bytes:\r\n", d.iface, got);
                HexLog(DATA, got);
            }
            if (d.map.x.size && d.map.y.size) {
                d.kind = 2;
                Control(0x21, 0x0B, 1, d.iface, 0, NULL);         /* report protocol */
            } else if (d.kind == 2) {                             /* layout seen in v11 */
                RtlZeroMemory(&d.map, sizeof(d.map));
                d.map.btn.size = 8;
                d.map.x.off = 8;  d.map.x.size = 16;
                d.map.y.off = 24; d.map.y.size = 16;
                d.map.wheel.off = 40; d.map.wheel.size = 8;
            } else {
                continue;                                         /* not mouse, not keyboard */
            }
        }
        Log("%s: interface=%u ep=%u mps=%u id=%u x=%u/%u y=%u/%u wheel=%u/%u\r\n",
            d.kind == 1 ? "keyboard" : "mouse", d.iface, d.ep, d.mps, d.map.id,
            d.map.x.off, d.map.x.size, d.map.y.off, d.map.y.size, d.map.wheel.off, d.map.wheel.size);
        dev[count++] = d;
    }
    return count;
}

static LONG Clamp(LONG v, LONG lim) { return v > lim ? lim : v < -lim ? -lim : v; }

static void Deliver(const INPUTDEV *d, const UCHAR *r, ULONG len)
{
    UCHAR out[8] = { 0 };
    LONG x, y;
    ULONG i;

    if (d->kind == 1) {
        if (len < 8) return;
        for (i = 0; i < 8; i++) out[i] = r[i];
    } else {
        if (d->map.id) {
            if (!len || r[0] != d->map.id) return;
            r++; len--;
        }
        x = Clamp(HidGet(r, len, d->map.x, TRUE), 32767);
        y = Clamp(HidGet(r, len, d->map.y, TRUE), 32767);
        out[0] = (UCHAR)HidGet(r, len, d->map.btn, FALSE);
        out[1] = (UCHAR)x; out[2] = (UCHAR)(x >> 8);
        out[3] = (UCHAR)y; out[4] = (UCHAR)(y >> 8);
        out[5] = (UCHAR)Clamp(HidGet(r, len, d->map.wheel, TRUE), 127);
    }
    InputPush(d->kind, out);
}

static void Release(const INPUTDEV *dev, ULONG count)      /* no stuck keys/buttons */
{
    static const UCHAR zero[8] = { 0 };
    ULONG i;
    for (i = 0; i < count; i++) InputPush(dev[i].kind, zero);
}

/* poll until unplugged (returns FALSE) or the device must be re-enumerated (TRUE) */
static BOOLEAN Poll(INPUTDEV *dev, ULONG count)
{
    UCHAR r[64] = { 0 };
    ULONG i, k, len, want;

    while (Rd(PORTSC) & 1) {
        for (i = 0; i < count; i++) {
            INPUTDEV *d = &dev[i];
            int st;

            /* one device: leave the request pending, so the schedule is not torn
             * down every few ms; two devices have to take turns */
            want = d->map.len > d->mps ? (d->map.len > 64 ? 64 : d->map.len) : d->mps;
            MakeTd(0, -1, 1, d->toggle, want, 0x400);
            st = Run(d->ep, d->mps, 0, count == 1 ? 500 : 10, FALSE);
            if (st == XFER_OK) {
                len = want - ((TD(0)->token >> 16) & 0x7FFF);
                if (len > want) len = 0;
                for (k = 0; k < len; k++) r[k] = DATA[k];
                d->toggle = XQH->token >> 31;      /* hardware counted the packets */
                d->errors = 0;
                if (d->seen < 3) {                     /* proof that data arrives */
                    d->seen++;
                    Log("report len=%u: %02X %02X %02X %02X %02X %02X %02X %02X\r\n", len,
                        r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
                }
                Deliver(d, r, len);
            } else if (st == XFER_NAK) {
                d->errors = 0;
            } else {
                if (!(Rd(PORTSC) & 1)) return FALSE;
                d->errors++;
                Log("ep %u error %u token=%08X\r\n", d->ep, d->errors, XQH->token);
                if (d->errors <= 2) {                  /* 1-2: just try again */
                    Sleep(20);
                } else if (d->errors <= 4) {           /* 3-4: CLEAR_FEATURE(ENDPOINT_HALT) */
                    if (Control(0x02, 1, 0, (USHORT)(0x80 | d->ep), 0, NULL)) d->toggle = 0;
                    Sleep(20);
                } else {
                    return TRUE;                       /* 5: reset port and start over */
                }
            }
        }
        Sleep(4);
    }
    return FALSE;
}

static void Worker(PVOID ctx)
{
    PHYSICAL_ADDRESS pa, low, high, none;
    INPUTDEV dev[MAXIN];
    ULONG count, fails = 0;
    BOOLEAN again;

    UNREFERENCED_PARAMETER(ctx);
    Mark(L"Stage", 2);
    Sleep(40000);                                   /* let Windows finish booting */
    pa.QuadPart = USB_PHYS;
    low.QuadPart = 0; none.QuadPart = 0; high.QuadPart = 0xBFFFFFFF;
    g_base = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    g_mem = MmAllocateContiguousMemorySpecifyCache(0x1000, low, high, none, MmNonCached);
    if (!g_base || !g_mem || (Rd(CAPLENGTH) & 0xFF) != 0x40) {
        Log("init failed base=%p mem=%p\r\n", g_base, g_mem);
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }
    RtlZeroMemory(g_mem, 0x1000);
    g_pa = MmGetPhysicalAddress(g_mem).LowPart;
    ExSetTimerResolution(10000, TRUE);              /* 1 ms sleeps: smooth cursor */
    Mark(L"Stage", 3);
    Log("ready, dma=%08X\r\n", g_pa);

    for (;;) {
        if (!Reset()) { Log("controller reset failed\r\n"); Sleep(2000); continue; }
        while (!(Rd(PORTSC) & 1)) Sleep(500);
        Sleep(300);                                 /* let the plug settle */
        if (!(Rd(PORTSC) & 1)) continue;
        PortReset();
        count = Enumerate(dev);
        if (!count) {
            Log("enumeration failed portsc=%08X\r\n", Rd(PORTSC));
            if (++fails >= 5) {                     /* unsupported device: wait for unplug */
                Log("giving up until unplugged\r\n");
                while (Rd(PORTSC) & 1) Sleep(500);
                fails = 0;
            }
            Sleep(1000);
            continue;
        }
        fails = 0;
        Mark(L"Stage", 4);
        again = Poll(dev, count);
        Release(dev, count);
        Log(again ? "recovering: reset port\r\n" : "unplugged\r\n");
    }
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    HANDLE t;
    NTSTATUS s;
    UNREFERENCED_PARAMETER(reg);
    Mark(L"Stage", 1);
    Log("rivaotg v13 start\r\n");
    s = InputInit(drv);
    if (!NT_SUCCESS(s)) { Log("input device failed %08X\r\n", s); return s; }
    s = PsCreateSystemThread(&t, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
    if (NT_SUCCESS(s)) ZwClose(t);
    return STATUS_SUCCESS;
}
