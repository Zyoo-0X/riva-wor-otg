/* kmin.h: the few kernel declarations otg.c needs, for building with "zig cc".
 * Struct offsets are checked against the mingw-w64 x64 DDK by build.sh (same layout). */
#pragma once
#include <stdarg.h>
#include <stddef.h>

typedef void VOID, *PVOID, *HANDLE;
typedef HANDLE *PHANDLE;
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN, KIRQL, *PKIRQL, CCHAR;
typedef char CHAR;
typedef short CSHORT;
typedef unsigned short USHORT, WCHAR, *PWSTR;
typedef const WCHAR *PCWSTR;
typedef int LONG, NTSTATUS;
typedef unsigned int ULONG, *PULONG;
typedef long long LONGLONG;
typedef unsigned long long ULONG_PTR, ULONGLONG;

#define TRUE 1
#define FALSE 0
#define NTAPI
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)

typedef union { struct { ULONG LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } UNICODE_STRING, *PUNICODE_STRING;
#define RTL_CONSTANT_STRING(s) { sizeof(s) - sizeof((s)[0]), sizeof(s), (PWSTR)(s) }
typedef struct {
    ULONG Length; HANDLE RootDirectory; PUNICODE_STRING ObjectName; ULONG Attributes;
    PVOID SecurityDescriptor, SecurityQualityOfService;
} OBJECT_ATTRIBUTES;
#define InitializeObjectAttributes(p, n, a, r, s) do { (p)->Length = sizeof(OBJECT_ATTRIBUTES); \
    (p)->RootDirectory = r; (p)->ObjectName = n; (p)->Attributes = a; \
    (p)->SecurityDescriptor = s; (p)->SecurityQualityOfService = NULL; } while (0)
typedef struct { union { NTSTATUS Status; PVOID Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK;

typedef struct DEVICE_OBJECT {
    CSHORT Type; USHORT Size; LONG ReferenceCount; PVOID DriverObject, NextDevice, AttachedDevice, CurrentIrp, Timer;
    ULONG Flags;
} DEVICE_OBJECT, *PDEVICE_OBJECT;

struct IRP;
typedef NTSTATUS DISPATCH(PDEVICE_OBJECT, struct IRP *);
typedef struct DRIVER_OBJECT {
    CSHORT Type, Size; PVOID DeviceObject; ULONG Flags; PVOID DriverStart; ULONG DriverSize;
    PVOID DriverSection, DriverExtension; UNICODE_STRING DriverName;
    PVOID HardwareDatabase, FastIoDispatch, DriverInit, DriverStartIo, DriverUnload;
    DISPATCH *MajorFunction[28];
} DRIVER_OBJECT, *PDRIVER_OBJECT;

typedef struct IO_STACK_LOCATION {
    UCHAR MajorFunction, MinorFunction, Flags, Control;
    union {
        struct {
            ULONG OutputBufferLength;
            __attribute__((aligned(8))) ULONG InputBufferLength;
            __attribute__((aligned(8))) ULONG IoControlCode;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
    } Parameters;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;

typedef struct IRP {
    CSHORT Type; USHORT Size; PVOID MdlAddress; ULONG Flags;
    union { PVOID MasterIrp; LONG IrpCount; PVOID SystemBuffer; } AssociatedIrp;
    PVOID ThreadListEntry[2];
    IO_STATUS_BLOCK IoStatus;
    UCHAR pad1[0xB8 - 0x40];
    PIO_STACK_LOCATION CurrentStackLocation;
} IRP, *PIRP;
#define IoGetCurrentIrpStackLocation(i) ((i)->CurrentStackLocation)

#define IRP_MJ_CREATE 0x00
#define IRP_MJ_CLOSE 0x02
#define IRP_MJ_DEVICE_CONTROL 0x0e
#define FILE_DEVICE_UNKNOWN 0x22
#define METHOD_BUFFERED 0
#define FILE_READ_ACCESS 1
#define FILE_WRITE_ACCESS 2
#define CTL_CODE(t, f, m, a) (((t) << 16) | ((a) << 14) | ((f) << 2) | (m))
#define FILE_DEVICE_SECURE_OPEN 0x100
#define DO_DEVICE_INITIALIZING 0x80
#define IO_NO_INCREMENT 0
#define RTL_REGISTRY_SERVICES 1
#define REG_DWORD 4
#define FILE_APPEND_DATA 4
#define SYNCHRONIZE 0x00100000
#define OBJ_CASE_INSENSITIVE 0x40
#define OBJ_KERNEL_HANDLE 0x200
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_SHARE_READ 1
#define FILE_SUPERSEDE 0
#define FILE_OPEN_IF 3
#define FILE_SYNCHRONOUS_IO_NONALERT 0x20
#define THREAD_ALL_ACCESS 0x1FFFFF
#define PAGE_READWRITE 0x04
#define PAGE_NOCACHE 0x200
#define MmNonCached 0
#define KernelMode 0

typedef ULONG_PTR KSPIN_LOCK, *PKSPIN_LOCK;

NTSTATUS RtlWriteRegistryValue(ULONG, PCWSTR, PCWSTR, ULONG, PVOID, ULONG);
VOID RtlInitUnicodeString(PUNICODE_STRING, PCWSTR);
NTSTATUS ZwCreateFile(PHANDLE, ULONG, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, LARGE_INTEGER *, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
NTSTATUS ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, IO_STATUS_BLOCK *, PVOID, ULONG, LARGE_INTEGER *, PULONG);
NTSTATUS ZwClose(HANDLE);
int _vsnprintf(char *, ULONG_PTR, const char *, va_list);
VOID KeDelayExecutionThread(CCHAR, BOOLEAN, LARGE_INTEGER *);
KIRQL KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK);
VOID KeReleaseSpinLock(PKSPIN_LOCK, KIRQL);
NTSTATUS IoCreateDevice(PDRIVER_OBJECT, ULONG, PUNICODE_STRING, ULONG, ULONG, BOOLEAN, PDEVICE_OBJECT *);
NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING, PUNICODE_STRING);
VOID IoDeleteDevice(PDEVICE_OBJECT);
VOID IofCompleteRequest(PIRP, CCHAR);
NTSTATUS PsCreateSystemThread(PHANDLE, ULONG, PVOID, HANDLE, PVOID, VOID (*)(PVOID), PVOID);
NTSTATUS PsTerminateSystemThread(NTSTATUS);
PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS, ULONG_PTR, ULONG);
PVOID MmAllocateContiguousMemorySpecifyCache(ULONG_PTR, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, int);
PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID);
ULONG ExSetTimerResolution(ULONG, BOOLEAN);
void *memset(void *, int, size_t);

#define RtlZeroMemory(p, n) memset((void *)(p), 0, (n))
#define KeInitializeSpinLock(l) (*(l) = 0)
#define KeAcquireSpinLock(l, i) (*(i) = KeAcquireSpinLockRaiseToDpc(l))
#define IoCompleteRequest IofCompleteRequest
#define KeMemoryBarrier() __asm__ __volatile__("dmb sy" ::: "memory")

static inline ULONG READ_REGISTER_ULONG(volatile ULONG *r)
{
    ULONG v = *r;
    __asm__ __volatile__("dsb ld" ::: "memory");
    return v;
}
static inline void WRITE_REGISTER_ULONG(volatile ULONG *r, ULONG v)
{
    __asm__ __volatile__("dsb st" ::: "memory");
    *r = v;
}
static inline void RtlStringCbVPrintfA(char *d, size_t n, const char *f, va_list a)
{
    _vsnprintf(d, n - 1, f, a);
    d[n - 1] = 0;
}
static inline void RtlStringCbLengthA(const char *s, size_t n, size_t *len)
{
    size_t i = 0;
    while (i < n && s[i]) i++;
    *len = i;
}
