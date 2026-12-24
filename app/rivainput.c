/* rivainput.exe: reads reports from the rivaotg driver and injects them with SendInput.
 * Runs hidden, needs Administrator. Started at logon by the task "rivainput". */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define IOCTL_RIVA_READ 0x22E000

typedef struct { BYTE kind, data[8]; } RPT;

static const BYTE modVk[8] = { VK_LCONTROL, VK_LSHIFT, VK_LMENU, VK_LWIN,
                               VK_RCONTROL, VK_RSHIFT, VK_RMENU, VK_RWIN };

static BYTE UsageToVk(BYTE u)
{
    static const BYTE t1[] = {                      /* usages 0x27..0x39 */
        '0', VK_RETURN, VK_ESCAPE, VK_BACK, VK_TAB, VK_SPACE, VK_OEM_MINUS, VK_OEM_PLUS,
        VK_OEM_4, VK_OEM_6, VK_OEM_5, VK_OEM_5, VK_OEM_1, VK_OEM_7, VK_OEM_3,
        VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_2, VK_CAPITAL };
    static const BYTE t2[] = {                      /* usages 0x46..0x65 */
        VK_SNAPSHOT, VK_SCROLL, VK_PAUSE, VK_INSERT, VK_HOME, VK_PRIOR, VK_DELETE, VK_END,
        VK_NEXT, VK_RIGHT, VK_LEFT, VK_DOWN, VK_UP, VK_NUMLOCK, VK_DIVIDE, VK_MULTIPLY,
        VK_SUBTRACT, VK_ADD, VK_RETURN, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4,
        VK_NUMPAD5, VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_NUMPAD0,
        VK_DECIMAL, VK_OEM_102, VK_APPS };
    if (u >= 0x04 && u <= 0x1D) return (BYTE)('A' + u - 0x04);
    if (u >= 0x1E && u <= 0x26) return (BYTE)('1' + u - 0x1E);
    if (u >= 0x27 && u <= 0x39) return t1[u - 0x27];
    if (u >= 0x3A && u <= 0x45) return (BYTE)(VK_F1 + u - 0x3A);
    if (u >= 0x46 && u <= 0x65) return t2[u - 0x46];
    return 0;
}

static void Key(BYTE vk, BOOL up)
{
    INPUT in = { 0 };
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if ((vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE ||
        vk == VK_LWIN || vk == VK_RWIN || vk == VK_RCONTROL || vk == VK_RMENU ||
        vk == VK_DIVIDE || vk == VK_APPS)
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (up) in.ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof(in));
}

static void Mouse(DWORD flags, LONG dx, LONG dy, LONG data)
{
    INPUT in = { 0 };
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.mouseData = (DWORD)data;
    SendInput(1, &in, sizeof(in));
}

static BYTE held[14], nHeld, buttons, repeatVk;
static DWORD repeatAt;

static BOOL Has(const BYTE *a, int n, BYTE v)
{
    int i;
    for (i = 0; i < n; i++) if (a[i] == v) return TRUE;
    return FALSE;
}

static void Keyboard(const BYTE *d)
{
    BYTE now[14], n = 0, vk;
    int i;

    if (d[2] == 1) return;                          /* too many keys at once */
    for (i = 0; i < 8; i++) if (d[0] & (1 << i)) now[n++] = modVk[i];
    for (i = 2; i < 8; i++) if ((vk = UsageToVk(d[i])) != 0) now[n++] = vk;
    for (i = 0; i < nHeld; i++)
        if (!Has(now, n, held[i])) { Key(held[i], TRUE); if (held[i] == repeatVk) repeatVk = 0; }
    for (i = 0; i < n; i++)
        if (!Has(held, nHeld, now[i])) {
            Key(now[i], FALSE);
            if (!Has(modVk, 8, now[i]) && now[i] != VK_CAPITAL && now[i] != VK_NUMLOCK) {
                repeatVk = now[i];
                repeatAt = GetTickCount() + 500;
            }
        }
    CopyMemory(held, now, n);
    nHeld = n;
}

static void MouseReport(const BYTE *d)
{
    static const DWORD down[5] = { MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_XDOWN, MOUSEEVENTF_XDOWN };
    static const DWORD up[5]   = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_XUP, MOUSEEVENTF_XUP };
    static const LONG  data[5] = { 0, 0, 0, XBUTTON1, XBUTTON2 };
    short dx = (short)(d[1] | (d[2] << 8)), dy = (short)(d[3] | (d[4] << 8));
    int i;

    if (dx || dy) Mouse(MOUSEEVENTF_MOVE, dx, dy, 0);
    for (i = 0; i < 5; i++)
        if ((d[0] ^ buttons) & (1 << i))
            Mouse((d[0] & (1 << i)) ? down[i] : up[i], 0, 0, data[i]);
    buttons = d[0];
    if (d[5]) Mouse(MOUSEEVENTF_WHEEL, 0, 0, (signed char)d[5] * WHEEL_DELTA);
}

static void ReleaseAll(void)
{
    static const BYTE zero[8] = { 0 };
    Keyboard(zero);
    MouseReport(zero);
}

int WINAPI wWinMain(HINSTANCE a, HINSTANCE b, PWSTR c, int show)
{
    RPT buf[64];
    HANDLE h;
    DWORD got, i;

    (void)a; (void)b; (void)c; (void)show;
    CreateMutexW(NULL, FALSE, L"Local\\rivainput");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    for (;;) {
        h = CreateFileW(L"\\\\.\\RivaOtg", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) { Sleep(2000); continue; }
        while (DeviceIoControl(h, IOCTL_RIVA_READ, NULL, 0, buf, sizeof(buf), &got, NULL)) {
            for (i = 0; i < got / sizeof(RPT); i++) {
                if (buf[i].kind == 1) Keyboard(buf[i].data);
                else if (buf[i].kind == 2) MouseReport(buf[i].data);
            }
            if (repeatVk && (LONG)(GetTickCount() - repeatAt) >= 0) {
                Key(repeatVk, FALSE);
                repeatAt = GetTickCount() + 33;
            }
            Sleep(5);
        }
        ReleaseAll();
        CloseHandle(h);
        Sleep(2000);
    }
}
