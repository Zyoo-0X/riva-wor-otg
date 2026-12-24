# rivainput.ps1: run on the PHONE as Administrator. Turns driver reports into input.
# powershell -ExecutionPolicy Bypass -File C:\rivainput.ps1     (Ctrl+C stops it)
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Riva {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr CreateFile(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool DeviceIoControl(IntPtr h, uint code, IntPtr inBuf, int inLen, byte[] outBuf, int outLen, out int got, IntPtr ov);
    [DllImport("user32.dll")]
    public static extern void mouse_event(uint flags, int dx, int dy, int data, UIntPtr extra);
    [DllImport("user32.dll")]
    public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@

$h = [Riva]::CreateFile('\\.\RivaOtg', [uint32]3221225472, 0, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero)
if ($h -eq [IntPtr](-1)) {
    Write-Host "Cannot open \\.\RivaOtg, error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
    exit 1
}

# HID usage -> Windows virtual key
$map = @{}
for ($i = 0; $i -lt 26; $i++) { $map[4 + $i] = 0x41 + $i }          # a-z
for ($i = 0; $i -lt 9; $i++)  { $map[0x1E + $i] = 0x31 + $i }       # 1-9
for ($i = 0; $i -lt 12; $i++) { $map[0x3A + $i] = 0x70 + $i }       # F1-F12
$more = 0x27,0x30, 0x28,0x0D, 0x29,0x1B, 0x2A,0x08, 0x2B,0x09, 0x2C,0x20, 0x2D,0xBD, 0x2E,0xBB,
        0x2F,0xDB, 0x30,0xDD, 0x31,0xDC, 0x33,0xBA, 0x34,0xDE, 0x35,0xC0, 0x36,0xBC, 0x37,0xBE,
        0x38,0xBF, 0x39,0x14, 0x49,0x2D, 0x4A,0x24, 0x4B,0x21, 0x4C,0x2E, 0x4D,0x23, 0x4E,0x22,
        0x4F,0x27, 0x50,0x25, 0x51,0x28, 0x52,0x26
for ($i = 0; $i -lt $more.Count; $i += 2) { $map[$more[$i]] = $more[$i + 1] }
$modVk = 0xA2, 0xA0, 0xA4, 0x5B, 0xA3, 0xA1, 0xA5, 0x5C
$extended = 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2D, 0x2E, 0x5B, 0x5C, 0xA3, 0xA5

function Send-Key($vk, $up) {
    $f = 0
    if ($extended -contains $vk) { $f = 1 }
    if ($up) { $f = $f -bor 2 }
    [Riva]::keybd_event([byte]$vk, 0, [uint32]$f, [UIntPtr]::Zero)
}
function Signed($b) { if ($b -gt 127) { $b - 256 } else { [int]$b } }
function Send-Mouse($flags, $dx, $dy, $data) { [Riva]::mouse_event($flags, $dx, $dy, $data, [UIntPtr]::Zero) }

$held = @()          # keys now down
$buttons = 0         # mouse buttons now down
$buf = New-Object byte[] 576
Write-Host "Running. Move the mouse or press keys."
try {
    while ($true) {
        $got = 0
        if (-not [Riva]::DeviceIoControl($h, 0x22E000, [IntPtr]::Zero, 0, $buf, $buf.Length, [ref]$got, [IntPtr]::Zero)) {
            Write-Host "Read failed, error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
            break
        }
        for ($o = 0; $o + 9 -le $got; $o += 9) {
            $d = $buf[($o + 1)..($o + 8)]
            if ($buf[$o] -eq 2) {                       # mouse: buttons, dx, dy, wheel
                $dx = Signed $d[1]; $dy = Signed $d[2]; $wheel = Signed $d[3]
                if ($dx -or $dy) { Send-Mouse 0x0001 $dx $dy 0 }
                foreach ($m in @(@(1, 0x0002, 0x0004), @(2, 0x0008, 0x0010), @(4, 0x0020, 0x0040))) {
                    if (($d[0] -band $m[0]) -ne ($buttons -band $m[0])) {
                        if ($d[0] -band $m[0]) { Send-Mouse $m[1] 0 0 0 } else { Send-Mouse $m[2] 0 0 0 }
                    }
                }
                $buttons = $d[0]
                if ($wheel) { Send-Mouse 0x0800 0 0 ($wheel * 120) }
            }
            elseif ($buf[$o] -eq 1) {                   # keyboard: modifiers, 0, six keys
                if ($d[2] -eq 1) { continue }           # too many keys at once
                $now = @()
                for ($i = 0; $i -lt 8; $i++) { if ($d[0] -band (1 -shl $i)) { $now += $modVk[$i] } }
                foreach ($u in $d[2..7]) { if ($map.ContainsKey([int]$u)) { $now += $map[[int]$u] } }
                foreach ($vk in $held) { if ($now -notcontains $vk) { Send-Key $vk $true } }
                foreach ($vk in $now) { if ($held -notcontains $vk) { Send-Key $vk $false } }
                $held = $now
            }
        }
        Start-Sleep -Milliseconds 8
    }
}
finally {
    foreach ($vk in $held) { Send-Key $vk $true }
    if ($buttons -band 1) { Send-Mouse 0x0004 0 0 0 }
    if ($buttons -band 2) { Send-Mouse 0x0010 0 0 0 }
    if ($buttons -band 4) { Send-Mouse 0x0040 0 0 0 }
}
