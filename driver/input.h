/* input.h: queue that hands input to rivainput.exe through \\.\RivaOtg
 * kind 1 = keyboard boot report: modifiers, 0, six key usages
 * kind 2 = mouse, normalised:    buttons, dx (int16 LE), dy (int16 LE), wheel (int8) */
#define IOCTL_RIVA_READ CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define QSIZE 128

typedef struct { UCHAR kind, data[8]; } RPT;

static RPT        g_q[QSIZE];
static ULONG      g_qFirst, g_qCount;
static KSPIN_LOCK g_qLock;

static void InputPush(UCHAR kind, const UCHAR *data)
{
    KIRQL irql;
    RPT *r;
    int i;

    KeAcquireSpinLock(&g_qLock, &irql);
    if (g_qCount == QSIZE) {                    /* nobody reading: drop the oldest */
        g_qFirst = (g_qFirst + 1) % QSIZE;
        g_qCount--;
    }
    r = &g_q[(g_qFirst + g_qCount) % QSIZE];
    r->kind = kind;
    for (i = 0; i < 8; i++) r->data[i] = data[i];
    g_qCount++;
    KeReleaseSpinLock(&g_qLock, irql);
}

static NTSTATUS NTAPI InputDispatch(PDEVICE_OBJECT dev, PIRP irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st = STATUS_SUCCESS;
    ULONG n = 0, max;
    RPT *out;
    KIRQL irql;
    UNREFERENCED_PARAMETER(dev);

    if (s->MajorFunction == IRP_MJ_CREATE) {    /* do not replay old keystrokes */
        KeAcquireSpinLock(&g_qLock, &irql);
        g_qCount = 0;
        KeReleaseSpinLock(&g_qLock, irql);
        Log("helper connected\r\n");
    } else if (s->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        if (s->Parameters.DeviceIoControl.IoControlCode != IOCTL_RIVA_READ) {
            st = STATUS_INVALID_DEVICE_REQUEST;
        } else {
            out = (RPT *)irp->AssociatedIrp.SystemBuffer;
            max = s->Parameters.DeviceIoControl.OutputBufferLength / sizeof(RPT);
            KeAcquireSpinLock(&g_qLock, &irql);
            while (n < max && g_qCount) {
                out[n++] = g_q[g_qFirst];
                g_qFirst = (g_qFirst + 1) % QSIZE;
                g_qCount--;
            }
            KeReleaseSpinLock(&g_qLock, irql);
        }
    }
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = n * sizeof(RPT);
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS InputInit(PDRIVER_OBJECT drv)
{
    UNICODE_STRING name, link;
    PDEVICE_OBJECT dev;
    NTSTATUS st;

    RtlInitUnicodeString(&name, L"\\Device\\RivaOtg");
    RtlInitUnicodeString(&link, L"\\DosDevices\\RivaOtg");
    KeInitializeSpinLock(&g_qLock);
    drv->MajorFunction[IRP_MJ_CREATE] = InputDispatch;
    drv->MajorFunction[IRP_MJ_CLOSE] = InputDispatch;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = InputDispatch;
    st = IoCreateDevice(drv, 0, &name, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, TRUE, &dev);
    if (!NT_SUCCESS(st)) return st;
    st = IoCreateSymbolicLink(&link, &name);
    if (!NT_SUCCESS(st)) { IoDeleteDevice(dev); return st; }
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return st;
}
