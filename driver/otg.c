/* rivaotg: stage 1: talk to ONE mouse/keyboard on the MSM8917 port (usbehci disabled).
 * Experimental. Log: C:\Windows\OtgDiag.txt */
#include <ntddk.h>
#include <ntstrsafe.h>

#define USB_PHYS   0x078DB000ULL   /* MSM8917 USB OTG controller */
#define CAPLENGTH  0x100
#define USBCMD     0x140
#define USBSTS     0x144
#define PORTSC     0x184
#define USBMODE    0x1A8
#define PORT_POWER 0x1000u
#define PORT_W1C   0x2Au           /* write-1-to-clear bits: write as 0 */

static PUCHAR g_base;
static ULONG  g_lines;

static void Log(const char *fmt, ...)
{
    char buf[200];
    size_t len = 0;
    va_list ap;
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\OtgDiag.txt");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE f;

    if (g_lines >= 200) return;
    g_lines++;
    va_start(ap, fmt);
    RtlStringCbVPrintfA(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    RtlStringCbLengthA(buf, sizeof(buf), &len);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&f, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL,
            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN_IF,
            FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        ZwWriteFile(f, NULL, NULL, NULL, &io, buf, (ULONG)len, NULL, NULL);
        ZwClose(f);
    }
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
static ULONG  g_var;               /* 0: two queue heads, 1: one, 2: one + default AHB */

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
    t->token = (toggle << 31) | (len << 16) | (3u << 10) | (pid << 8) | 0x80;
    t->buf[0] = PA(off);
}

/* run qTDs 0..last on one endpoint; TRUE when all finished without error */
static BOOLEAN Run(ULONG ep, ULONG mps, int last, ULONG ms, BOOLEAN control)
{
    ULONG i;
    int k;
    BOOLEAN ok = TRUE;

    RtlZeroMemory((PVOID)XQH, sizeof(QH));
    XQH->link = PA(0) | 2;
    XQH->chr = g_addr | (ep << 8) | (g_speed == 1 ? (1u << 12) : g_speed == 2 ? (2u << 12) : 0)
             | (1u << 14) | (mps << 16) | ((control && g_speed != 2) ? (1u << 27) : 0);
    XQH->cap = (1u << 30) | (g_speed == 2 ? 0 : (1u << 23));  /* built-in TT: hub 0, port 1 */
    XQH->next = PA(0x100);
    XQH->alt = 1;
    if (g_var) {                                   /* single queue head, its own list head */
        XQH->link = PA(0x080) | 2;
        XQH->chr |= 1u << 15;
    }
    Wr(0x098, g_var == 2 ? 0 : 8);
    Wr(0x158, g_var ? PA(0x080) : PA(0));          /* restart the list (schedule is off) */
    KeMemoryBarrier();
    Wr(USBCMD, Rd(USBCMD) | 0x20);                 /* async schedule on */
    for (i = 0; i < ms; i++) {
        if ((TD(last)->token & 0x80) == 0) break;
        if (XQH->token & 0x40) break;              /* halted */
        Sleep(1);
    }
    if ((TD(last)->token & 0x80) && control) {     /* debug: state while still running */
        Log("XFER cmd=%08X sts=%08X list=%08X portsc=%08X\r\n", Rd(USBCMD), Rd(USBSTS), Rd(0x158), Rd(PORTSC));
        Log("XFER pa=%08X head=%08X/%08X qh=%08X chr=%08X cap=%08X\r\n", g_pa, HEAD->link, HEAD->cur, XQH->link, XQH->chr, XQH->cap);
        Log("XFER cur=%08X next=%08X tok=%08X td0=%08X td1=%08X ahb=%08X/%08X\r\n",
            XQH->cur, XQH->next, XQH->token, TD(0)->token, TD(1)->token, Rd(0x090), Rd(0x098));
    }
    Wr(USBCMD, Rd(USBCMD) & ~0x20u);
    Wait(USBSTS, 0x8000, 0);
    for (k = 0; k <= last; k++)
        if (TD(k)->token & 0xC0) ok = FALSE;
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
    Wr(USBMODE, 0x13);                             /* host */
    Wr(PORTSC, 0x80000000u | PORT_POWER);          /* ULPI PHY, as Linux msm_otg */
    Sleep(100);
    Wr(0x090, 0);                                  /* AHB settings as Linux msm_otg */
    Wr(0x098, 8);
    Wr(0x148, 0);                                  /* no interrupts: we poll */
    HEAD->link = PA(0x080) | 2;                    /* head -> work queue -> head */
    HEAD->chr = 1u << 15;
    HEAD->next = 1; HEAD->alt = 1; HEAD->token = 0x40;
    Wr(0x158, PA(0));                              /* async list */
    Wr(USBCMD, 0x00080001);                        /* run */
    Wr(PORTSC, (Rd(PORTSC) & ~PORT_W1C) | PORT_POWER);
    return TRUE;
}

static void Device(void)
{
    ULONG ep = 0, mps = 8, toggle = 0, i, total, reports = 0, v;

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

    for (i = 0; i < 3; i++) {                      /* try 3 methods */
        g_var = i;
        if (Control(0x80, 6, 0x0100, 8)) { Log("method %u works\r\n", i); break; }
        Log("method %u failed\r\n", i);
        Sleep(100);
    }
    if (i == 3) { Log("descriptor failed token=%08X td=%08X sts=%08X\r\n", XQH->token, TD(0)->token, Rd(USBSTS)); return; }
    g_mps0 = DATA[7];
    Log("device ok: mps0=%u class=%u\r\n", g_mps0, DATA[4]);
    if (!Control(0x00, 5, 1, 0)) { Log("set address failed\r\n"); return; }
    Sleep(20);
    g_addr = 1;
    if (!Control(0x80, 6, 0x0200, 64))             /* short answer is normal */
        if (DATA[1] != 2) { Log("config failed\r\n"); return; }
    total = DATA[2] > 64 ? 64 : DATA[2];
    for (i = 0; i + 6 < total && DATA[i]; i += DATA[i])
        if (DATA[i + 1] == 5 && (DATA[i + 2] & 0x80) && (DATA[i + 3] & 3) == 3) {
            ep = DATA[i + 2] & 15;
            mps = DATA[i + 4];
            break;
        }
    if (!ep || mps > 64) { Log("no input endpoint\r\n"); return; }
    if (!Control(0x00, 9, 1, 0)) { Log("set config failed\r\n"); return; }
    Control(0x21, 0x0B, 0, 0);                     /* boot protocol */
    Log("READY ep=%u mps=%u. move the mouse / press keys\r\n", ep, mps);

    while (Rd(PORTSC) & 1) {
        MakeTd(0, -1, 1, toggle, mps, 0x400);
        if (Run(ep, mps, 0, 20, FALSE)) {
            toggle ^= 1;
            if (reports < 60) {
                reports++;
                Log("data %02X %02X %02X %02X %02X %02X %02X %02X\r\n", DATA[0], DATA[1],
                    DATA[2], DATA[3], DATA[4], DATA[5], DATA[6], DATA[7]);
            }
        } else if (XQH->token & 0x40) {
            Log("endpoint halted token=%08X\r\n", XQH->token);
            return;
        }
        Sleep(8);
    }
    Log("unplugged\r\n");
}

static void Worker(PVOID ctx)
{
    PHYSICAL_ADDRESS pa, low, high, none;
    ULONG last = 0;
    UNREFERENCED_PARAMETER(ctx);
    Sleep(40000);
    pa.QuadPart = USB_PHYS;
    low.QuadPart = 0; high.QuadPart = 0xFFFFF000; none.QuadPart = 0;
    g_base = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    g_mem = MmAllocateContiguousMemorySpecifyCache(0x1000, low, high, none, MmNonCached);
    if (!g_base || !g_mem || (Rd(CAPLENGTH) & 0xFF) != 0x40) {
        Log("init failed\r\n");
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }
    RtlZeroMemory(g_mem, 0x1000);
    g_pa = MmGetPhysicalAddress(g_mem).LowPart;
    if (!Reset()) { Log("reset failed\r\n"); PsTerminateSystemThread(STATUS_UNSUCCESSFUL); return; }
    Log("controller ready, plug the mouse\r\n");
    for (;;) {
        ULONG p = Rd(PORTSC);
        if (p != last) { last = p; Log("portsc=%08X mode=%08X\r\n", p, Rd(USBMODE)); }
        if (p & 1) {
            Device();
            while (Rd(PORTSC) & 1) Sleep(500);     /* wait for unplug */
            Reset();
        }
        Sleep(500);
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    HANDLE t;
    NTSTATUS s;
    UNREFERENCED_PARAMETER(drv);
    UNREFERENCED_PARAMETER(reg);
    Log("rivaotg v8 start\r\n");
    s = PsCreateSystemThread(&t, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
    if (NT_SUCCESS(s)) ZwClose(t);
    return s;
}
