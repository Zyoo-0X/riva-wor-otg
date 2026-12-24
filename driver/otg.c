/* rivaotg: keeps the MSM8917 ChipIdea USB controller in host mode.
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

    if (g_lines >= 300) return;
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

static void Worker(PVOID ctx)
{
    ULONG mode, port, lastMode = ~0u, lastPort = ~0u;
    PHYSICAL_ADDRESS pa;
    UNREFERENCED_PARAMETER(ctx);

    Sleep(10000);                   /* usbehci does the real USB work */
    pa.QuadPart = USB_PHYS;
    g_base = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!g_base) { Log("map failed\r\n"); PsTerminateSystemThread(STATUS_UNSUCCESSFUL); return; }

    if ((Rd(CAPLENGTH) & 0xFF) != 0x40) {   /* not the expected controller: touch nothing */
        Log("unexpected CAPLENGTH %08X, stop\r\n", Rd(CAPLENGTH));
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }

    for (;;) {
        mode = Rd(USBMODE);
        port = Rd(PORTSC);
        if (mode != lastMode || port != lastPort) {
            /* speed: 0=full 1=low 2=high 3=none */
            Log("mode=%08X portsc=%08X speed=%u cmd=%08X sts=%08X\r\n",
                mode, port, (port >> 26) & 3, Rd(USBCMD), Rd(USBSTS));
            lastMode = mode;
            lastPort = port;
        }
        if ((mode & 3) == 0) {      /* idle after a controller reset */
            Wr(USBMODE, mode | 0x13); /* 3 = host, 0x10 = stream disable */
            /* same setup as Linux msm_otg: ULPI PHY and AHB bus */
            Wr(PORTSC, (Rd(PORTSC) & ~(PORT_W1C | 0xC0000000u)) | 0x80000000u | PORT_POWER);
            Wr(0x090, 0);
            Wr(0x098, 8);
            Log("set host: mode now %08X\r\n", Rd(USBMODE));
        }
        port = Rd(PORTSC);
        if (!(port & PORT_POWER)) {
            Wr(PORTSC, (port & ~PORT_W1C) | PORT_POWER);
            Log("port power: portsc now %08X\r\n", Rd(PORTSC));
        }
        Sleep(10);                  /* restore host mode quickly */
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    HANDLE t;
    NTSTATUS s;
    UNREFERENCED_PARAMETER(drv);
    UNREFERENCED_PARAMETER(reg);
    Log("rivaotg v6 start\r\n");
    s = PsCreateSystemThread(&t, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
    if (NT_SUCCESS(s)) ZwClose(t);
    return s;
}
