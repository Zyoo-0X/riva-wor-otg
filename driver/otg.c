/* rivaotg v11: diagnostic for ONE mouse/keyboard on the MSM8917 port (usbehci disabled).
 * Tries 5 controller setups. Input reaches Windows only while rivainput.ps1 runs.
 * Log: C:\Windows\OtgDiag11.txt   Breadcrumb: Services\rivaotg value Stage */
#include <ntddk.h>
#include <ntstrsafe.h>
#include "input.h"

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
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\OtgDiag11.txt");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE f;
    NTSTATUS st;

    if (g_lines >= 500) return;
    g_lines++;
    va_start(ap, fmt);
    RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    RtlStringCbLengthA(buf, sizeof(buf), &len);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&f, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL,
            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN_IF,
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

typedef struct { const char *name; UCHAR lowmem, linuxgen, preload; ULONG mode; } CFG;
static const CFG g_cfgs[] = {       /* one change at a time */
    { "A v8-base+IOC",    0, 0, 0, 0x13 },
    { "B low-mem",        1, 0, 0, 0x13 },
    { "C +linux-genconf", 1, 1, 0, 0x13 },
    { "D +stream-on",     1, 1, 0, 0x03 },
    { "E +preload",       1, 1, 1, 0x03 },
};
static const CFG *g_cfg = &g_cfgs[0];
static PUCHAR g_memHi, g_memLo;
static ULONG  g_paHi, g_paLo;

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

static BOOLEAN g_verbose;

/* run qTDs 0..last on one endpoint; TRUE when all finished without error */
static BOOLEAN Run(ULONG ep, ULONG mps, int last, ULONG ms, BOOLEAN control)
{
    ULONG i, sts = 0;
    int k;
    BOOLEAN ok = TRUE;

    RtlZeroMemory((PVOID)XQH, sizeof(QH));
    XQH->link = PA(0) | 2;
    XQH->chr = g_addr | (ep << 8) | (g_speed == 1 ? (1u << 12) : g_speed == 2 ? (2u << 12) : 0)
             | (1u << 14) | (mps << 16) | ((control && g_speed != 2) ? (1u << 27) : 0);
    XQH->cap = (1u << 30) | (g_speed == 2 ? 0 : (1u << 23));  /* built-in TT: hub 0, port 1 */
    XQH->next = PA(0x100);
    XQH->alt = 1;
    if (g_cfg->preload) {                          /* skip the qTD fetch */
        XQH->cur = PA(0x100);
        XQH->next = TD(0)->next;
        XQH->buf[0] = TD(0)->buf[0];
        XQH->token = TD(0)->token;
    }
    Wr(USBSTS, Rd(USBSTS) & 0x3F);                 /* clear old status bits */
    Wr(ASYNCADDR, PA(0));
    KeMemoryBarrier();
    Wr(USBCMD, Rd(USBCMD) | 0x20);                 /* async schedule on */
    for (i = 0; i < ms; i++) {
        sts |= Rd(USBSTS);
        if ((TD(last)->token & 0x80) == 0) break;
        if (XQH->token & 0x40) break;              /* halted */
        Sleep(1);
    }
    for (k = 0; k <= last; k++)
        if (TD(k)->token & 0xC0) ok = FALSE;
    if (g_verbose) {
        Log("XFER ok=%u sts_seen=%08X (bit0=done bit1=err bit4=hosterr) cmd=%08X\r\n", ok, sts, Rd(USBCMD));
        Log("XFER qh chr=%08X cap=%08X cur=%08X next=%08X tok=%08X\r\n",
            XQH->chr, XQH->cap, XQH->cur, XQH->next, XQH->token);
        Log("XFER td0=%08X td1=%08X td2=%08X async=%08X pa=%08X portsc=%08X\r\n",
            TD(0)->token, TD(1)->token, TD(2)->token, Rd(ASYNCADDR), g_pa, Rd(PORTSC));
    }
    Wr(USBCMD, Rd(USBCMD) & ~0x20u);
    Wait(USBSTS, 0x8000, 0);
    return ok;
}

static BOOLEAN Control(UCHAR type, UCHAR req, USHORT val, USHORT len)
{
    BOOLEAN in = (type & 0x80) != 0;
    SETUP[0] = type; SETUP[1] = req;
    SETUP[2] = (UCHAR)val; SETUP[3] = (UCHAR)(val >> 8);
    SETUP[4] = 0; SETUP[5] = 0;
    SETUP[6] = (UCHAR)len; SETUP[7] = (UCHAR)(len >> 8);
    RtlZeroMemory(DATA, 64);
    if (len) {
        MakeTd(0, 1, 2, 0, 8, 0x300);
        MakeTd(1, 2, in ? 1 : 0, 1, len, 0x400);
        MakeTd(2, -1, in ? 0 : 1, 1, 0, 0x400);
        return Run(0, g_mps0, 2, 500, TRUE);
    }
    MakeTd(0, 1, 2, 0, 8, 0x300);
    MakeTd(1, -1, 1, 1, 0, 0x400);
    return Run(0, g_mps0, 1, 500, TRUE);
}

static BOOLEAN Reset(void)
{
    Wr(USBCMD, Rd(USBCMD) & ~1u);
    Wait(USBSTS, 0x1000, 0x1000);
    Wr(USBCMD, 2);                                 /* controller reset */
    if (!Wait(USBCMD, 2, 0)) return FALSE;
    Wr(USBMODE, g_cfg->mode);                      /* host */
    Wr(PORTSC, 0x80000000u | PORT_POWER);          /* ULPI PHY, as Linux msm_otg */
    Sleep(100);
    Wr(0x090, 0);                                  /* AHB settings as Linux msm_otg */
    Wr(0x098, 8);
    if (g_cfg->linuxgen) {                         /* Linux ci_hdrc_msm after reset */
        Wr(GENCONFIG, Rd(GENCONFIG) & ~(1u << 4));
        Wr(GENCONFIG2, Rd(GENCONFIG2) & ~(1u << 19));
    }
    Wr(USBINTR, 0);                                /* no interrupts: we poll */
    HEAD->link = PA(0x080) | 2;                    /* head -> work queue -> head */
    HEAD->chr = 1u << 15;
    HEAD->next = 1; HEAD->alt = 1; HEAD->token = 0x40;
    Wr(0x158, PA(0));                              /* async list */
    Wr(USBCMD, 0x00080001);                        /* run */
    Wr(PORTSC, (Rd(PORTSC) & ~PORT_W1C) | PORT_POWER);
    return Wait(USBSTS, 0x1000, 0);                /* must be running before port reset */
}

static void DumpRegs(const char *tag)
{
    static const USHORT r[] = {
        0x000, 0x004, 0x008, 0x090, 0x098, 0x09C, 0x0A0, 0x100, 0x104, 0x108,
        0x140, 0x144, 0x148, 0x154, 0x158, 0x15C, 0x160, 0x164, 0x170, 0x184,
        0x1A4, 0x1A8, 0x240, 0x278 };
    ULONG i;
    for (i = 0; i < 24; i += 4)
        Log("REG %s %03X=%08X %03X=%08X %03X=%08X %03X=%08X\r\n", tag,
            r[i], Rd(r[i]), r[i + 1], Rd(r[i + 1]), r[i + 2], Rd(r[i + 2]), r[i + 3], Rd(r[i + 3]));
}

static void DumpUlpi(void)
{
    static const UCHAR r[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x07, 0x0A, 0x13, 0x15 };
    ULONG i, v;
    BOOLEAN ok;
    for (i = 0; i < sizeof(r); i++) {
        Wr(ULPIVIEW, 1u << 31);                    /* wake */
        Wait(ULPIVIEW, 1u << 31, 0);
        Wr(ULPIVIEW, (1u << 30) | ((ULONG)r[i] << 16));
        ok = Wait(ULPIVIEW, 1u << 30, 0);
        v = Rd(ULPIVIEW);
        Log("ULPI %02X=%02X ok=%u\r\n", r[i], (v >> 8) & 0xFF, ok);
    }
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
    v = Rd(PORTSC);
    g_speed = (v >> 26) & 3;                       /* 0=full 1=low 2=high */
    g_addr = 0; g_mps0 = 8;
    Log("port reset: portsc=%08X speed=%u\r\n", v, g_speed);

}

static void Session(void)
{
    ULONG ep = 0, mps = 8, toggle = 0, i, total, reports = 0;
    UCHAR proto = 0, kind = 0;

    g_mps0 = DATA[7];
    Log("device ok: mps0=%u class=%u\r\n", g_mps0, DATA[4]);
    g_verbose = FALSE;
    if (!Control(0x00, 5, 1, 0)) { Log("set address failed\r\n"); return; }
    Sleep(20);
    g_addr = 1;
    if (!Control(0x80, 6, 0x0200, 64))             /* short answer is normal */
        if (DATA[1] != 2) { Log("config failed\r\n"); return; }
    total = DATA[2] > 64 ? 64 : DATA[2];
    for (i = 0; i + 6 < total && DATA[i]; i += DATA[i]) {
        if (DATA[i + 1] == 4) proto = DATA[i + 7];
        if (DATA[i + 1] == 5 && (DATA[i + 2] & 0x80) && (DATA[i + 3] & 3) == 3) {
            ep = DATA[i + 2] & 15;
            mps = DATA[i + 4];
            kind = proto;
            break;
        }
    }
    if (!ep || mps > 64) { Log("no input endpoint\r\n"); return; }
    if (!Control(0x00, 9, 1, 0)) { Log("set config failed\r\n"); return; }
    Control(0x21, 0x0B, 0, 0);                     /* boot protocol */
    Log("protocol=%u (1=keyboard 2=mouse)\r\n", kind);
    Log("READY ep=%u mps=%u. move the mouse / press keys\r\n", ep, mps);

    while (Rd(PORTSC) & 1) {
        RtlZeroMemory(DATA, 8);
        MakeTd(0, -1, 1, toggle, mps, 0x400);
        if (Run(ep, mps, 0, 20, FALSE)) {
            toggle ^= 1;
            if (kind == 1 || kind == 2) InputPush(kind, DATA);
            if (reports < 60) {
                reports++;
                Log("data %02X %02X %02X %02X %02X %02X %02X %02X\r\n", DATA[0], DATA[1],
                    DATA[2], DATA[3], DATA[4], DATA[5], DATA[6], DATA[7]);
            }
        } else if (XQH->token & 0x40) {
            Log("endpoint halted token=%08X\r\n", XQH->token);
            break;
        }
        Sleep(8);
    }
    if (kind == 1 || kind == 2) {                  /* release keys and buttons */
        RtlZeroMemory(DATA, 8);
        InputPush(kind, DATA);
    }
}

static void Matrix(void)
{
    ULONG i, n;
    for (i = 0; i < sizeof(g_cfgs) / sizeof(g_cfgs[0]); i++) {
        g_cfg = &g_cfgs[i];
        g_mem = (g_cfg->lowmem && g_memLo) ? g_memLo : g_memHi;
        g_pa = (g_cfg->lowmem && g_memLo) ? g_paLo : g_paHi;
        Log("=== %s mode=%02X mem=%08X ===\r\n", g_cfg->name, g_cfg->mode, g_pa);
        if (!Reset()) { Log("reset failed\r\n"); continue; }
        for (n = 0; n < 30 && !(Rd(PORTSC) & 1); n++) Sleep(100);
        if (!(Rd(PORTSC) & 1)) { Log("no device portsc=%08X\r\n", Rd(PORTSC)); continue; }
        PortReset();
        if (i == 0) { DumpRegs("host"); DumpUlpi(); }
        if (i == 2) DumpRegs("linux");
        g_verbose = TRUE;
        if (Control(0x80, 6, 0x0100, 8)) {
            Log(">>> %s WORKS\r\n", g_cfg->name);
            Session();
            return;
        }
        Log(">>> %s failed\r\n", g_cfg->name);
    }
    Log("ALL FAILED - send this whole file\r\n");
}

static void Worker(PVOID ctx)
{
    PHYSICAL_ADDRESS pa, low, high, none;
    UNREFERENCED_PARAMETER(ctx);
    Mark(L"Stage", 2);
    Log("thread alive, waiting 40 s\r\n");
    Sleep(40000);
    pa.QuadPart = USB_PHYS;
    low.QuadPart = 0; none.QuadPart = 0;
    g_base = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    high.QuadPart = 0xFFFFF000;
    g_memHi = MmAllocateContiguousMemorySpecifyCache(0x1000, low, high, none, MmNonCached);
    high.QuadPart = 0xBFFFFFFF;
    g_memLo = MmAllocateContiguousMemorySpecifyCache(0x1000, low, high, none, MmNonCached);
    if (!g_base || !g_memHi || (Rd(CAPLENGTH) & 0xFF) != 0x40) {
        Log("init failed\r\n");
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }
    RtlZeroMemory(g_memHi, 0x1000);
    g_paHi = MmGetPhysicalAddress(g_memHi).LowPart;
    if (g_memLo) {
        RtlZeroMemory(g_memLo, 0x1000);
        g_paLo = MmGetPhysicalAddress(g_memLo).LowPart;
    }
    g_mem = g_memHi;
    g_pa = g_paHi;
    Mark(L"Stage", 3);
    Log("dma hi=%08X lo=%08X\r\n", g_paHi, g_paLo);
    DumpRegs("boot");                              /* state left by UEFI */
    for (;;) {
        g_cfg = &g_cfgs[0];
        g_mem = g_memHi;
        g_pa = g_paHi;
        if (!Reset()) Log("reset failed\r\n");
        Log("waiting for device portsc=%08X\r\n", Rd(PORTSC));
        while (!(Rd(PORTSC) & 1)) Sleep(500);
        Matrix();
        Mark(L"Stage", 4);
        while (Rd(PORTSC) & 1) Sleep(500);         /* wait for unplug */
        Log("unplugged\r\n");
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    HANDLE t;
    NTSTATUS s;
    UNREFERENCED_PARAMETER(reg);
    Mark(L"Stage", 1);
    Log("rivaotg v11 start\r\n");
    Log("input device status=%08X\r\n", InputInit(drv));
    s = PsCreateSystemThread(&t, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
    if (NT_SUCCESS(s)) ZwClose(t);
    else InputRemove();
    return s;
}
