#!/usr/bin/env python3
"""Run the real out/rivaotg.sys in an ARM64 emulator with a model of the MSM8917 EHCI
controller and USB devices. This checks the binary and the driver logic, NOT real silicon.
Usage: python3 tools/sim.py [path/to/rivaotg.sys]     (pip install unicorn pefile)"""
import sys, struct, re, pefile
from unicorn import *
from unicorn.arm64_const import *

SYS = sys.argv[1] if len(sys.argv) > 1 else 'out/rivaotg.sys'
MMIO, DMA, STUB, HEAP, STACK, SENT = 0x50000000, 0x80000000, 0x60000000, 0x61000000, 0x70000000, 0x6F000000
XR = [UC_ARM64_REG_X0 + i for i in range(8)]

def cfg_desc(ifaces):
    body = b''
    for n, i in enumerate(ifaces):
        body += bytes([9, 4, n, 0, 1, 3, i['sub'], i['proto'], 0])
        body += bytes([9, 0x21, 0x11, 1, 0, 1, 0x22, len(i['rd']) & 255, len(i['rd']) >> 8])
        body += bytes([7, 5, 0x81 + n, 3, i['mps'], 0, 10])
    return bytes([9, 2, (9 + len(body)) & 255, 0, len(ifaces), 1, 0, 0xA0, 50]) + body

def mouse_rd(report_id=0, extra=0, before_wheel=0):
    rid = [0x85, report_id] if report_id else []
    pad = [0x75, 8, 0x95, extra, 0x81, 1] if extra else []
    gap = [0x75, 8, 0x95, before_wheel, 0x81, 1] if before_wheel else []
    return bytes([5,1, 9,2, 0xA1,1] + rid + [9,1, 0xA1,0, 5,9, 0x19,1, 0x29,3, 0x15,0, 0x25,1,
        0x95,3, 0x75,1, 0x81,2, 0x95,1, 0x75,5, 0x81,3, 5,1, 9,0x30, 9,0x31, 0x16,1,0x80,
        0x26,0xFF,0x7F, 0x75,16, 0x95,2, 0x81,6] + gap + [9,0x38, 0x15,0x81, 0x25,0x7F, 0x75,8, 0x95,1,
        0x81,6] + pad + [0xC0, 0xC0])

PAD_RD = bytes([5,1, 9,5, 0xA1,1, 5,9, 0x19,1, 0x29,8, 0x75,1, 0x95,8, 0x81,2,
                5,1, 9,0x30, 9,0x31, 0x15,0, 0x26,0xFF,0, 0x75,8, 0x95,2, 0x81,2, 0xC0])

class Device:
    def __init__(self, ifaces, speed=1):
        self.ifaces, self.speed = ifaces, speed          # speed: 0 full, 1 low
        self.bus_reset()
    def bus_reset(self):
        n = len(self.ifaces)
        self.addr = 0; self.configured = False; self.pending = b''; self.status_addr = None
        self.queue = [[] for _ in range(n)]; self.tog = [0] * n
        self.stall = [False] * n; self.errors = 0; self.protocol = [1] * n; self.cleared = 0
    def setup(self, p):
        t, req, val, idx, ln = struct.unpack('<BBHHH', p)
        d = None
        if (t, req) == (0x80, 6) and val >> 8 == 1:
            d = bytes([18,1,0x10,1,0,0,0,8, 0x6d,4, 0x77,0xc0, 0,0x72, 1,2,0,1])
        elif (t, req) == (0x80, 6) and val >> 8 == 2: d = cfg_desc(self.ifaces)
        elif (t, req) == (0x81, 6) and val >> 8 == 0x22: d = self.ifaces[idx]['rd']
        elif (t, req) == (0, 5): self.status_addr = val; d = b''
        elif (t, req) == (0, 9): self.configured = True; d = b''
        elif (t, req) == (0x21, 0x0B): self.protocol[idx] = val; d = b''
        elif (t, req) == (0x21, 0x0A): d = b''
        elif (t, req) == (2, 1):
            i = (idx & 15) - 1; self.stall[i] = False; self.tog[i] = 0; self.cleared += 1; d = b''
        self.pending = None if d is None else d[:ln]

class Sim:
    def __init__(self):
        self.now = 0; self.events = []; self.log = ''; self.got = []; self.dev = None
        self.heap = HEAP; self.marks = {}; self.align = []; self.helper = False
        self.worker = None; self.in_nested = False; self.enums = 0
        pe = pefile.PE(SYS); base = pe.OPTIONAL_HEADER.ImageBase
        u = self.u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        u.mem_map(base, (pe.OPTIONAL_HEADER.SizeOfImage + 0xFFF) & ~0xFFF)
        u.mem_write(base, pe.get_memory_mapped_image())
        for a, s in ((DMA, 0x1000), (STUB, 0x1000), (HEAP, 0x100000), (STACK, 0x40000), (SENT, 0x1000)):
            u.mem_map(a, s)
        self.names = []
        for d in pe.DIRECTORY_ENTRY_IMPORT:
            for imp in d.imports:
                addr = STUB + 8 * len(self.names)
                u.mem_write(imp.address, struct.pack('<Q', addr))
                u.mem_write(addr, b'\xc0\x03\x5f\xd6')            # ret
                self.names.append(imp.name.decode())
        u.hook_add(UC_HOOK_CODE, lambda uc, a, s, d: uc.emu_stop(), begin=STUB, end=STUB + 0xFFF)
        u.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self.check_align, begin=DMA, end=DMA + 0xFFF)
        u.mmio_map(MMIO, 0x1000, self.rd, None, self.wr, None)
        self.entry = base + pe.OPTIONAL_HEADER.AddressOfEntryPoint
        self.reset_hc()

    def check_align(self, uc, access, addr, size, value, data):
        if addr % size: self.align.append((hex(addr), size))

    # ---- controller registers
    def reset_hc(self):
        self.regs = {0x100: 0x01000040, 0x09C: 0x035B0830, 0x0A0: 0x0038FF60}
    def rd(self, uc, off, size, data):
        r = self.regs
        if off == 0x144:
            c = r.get(0x140, 0)
            return (0 if c & 1 else 0x1000) | (0x8000 if c & 0x20 else 0)
        if off == 0x184:
            v = r.get(off, 0) & ~0x0C000001
            if self.dev: v |= 1 | (self.dev.speed << 26)
            return v
        return r.get(off, 0)
    def wr(self, uc, off, size, val, data):
        if off == 0x140 and val & 2:
            self.reset_hc(); return
        if off == 0x184 and self.regs.get(off, 0) & 0x100 and not val & 0x100 and self.dev:
            self.dev.bus_reset(); self.enums += 1
        if off != 0x144: self.regs[off] = val

    # ---- memory helpers
    def r32(self, a): return struct.unpack('<I', self.u.mem_read(a, 4))[0]
    def w32(self, a, v): self.u.mem_write(a, struct.pack('<I', v & 0xFFFFFFFF))

    # ---- async schedule
    def hc_run(self):
        c = self.regs.get(0x140, 0)
        if c & 0x21 != 0x21 or not self.dev: return
        head = self.regs.get(0x158, 0) & ~31
        if not head: return
        qh = self.r32(head) & ~31
        for _ in range(4):
            if qh == head: break
            self.transaction(qh); qh = self.r32(qh) & ~31
    def transaction(self, qh):
        tok = self.r32(qh + 0x18)
        if tok & 0x40: return
        if not tok & 0x80:
            nxt = self.r32(qh + 0x10)
            if nxt & 1: return
            td = nxt & ~31; tok = self.r32(td + 8)
            if not tok & 0x80: return
            self.w32(qh + 0x0C, td); self.w32(qh + 0x10, self.r32(td)); self.w32(qh + 0x14, self.r32(td + 4))
            self.w32(qh + 0x18, tok); self.w32(qh + 0x1C, self.r32(td + 12))
        # what the board needs (reported as "config C")
        if (self.regs.get(0x9C, 0) & 0x10 or self.regs.get(0xA0, 0) & 0x80000
                or self.regs.get(0x1A8) != 0x13 or qh >= 0xC0000000): return
        dev = self.dev
        chr_ = self.r32(qh + 4); td = self.r32(qh + 0x0C); buf = self.r32(qh + 0x1C)
        addr, ep, eps, mps = chr_ & 127, (chr_ >> 8) & 15, (chr_ >> 12) & 3, (chr_ >> 16) & 0x7FF
        pid, n, toggle = (tok >> 8) & 3, (tok >> 16) & 0x7FFF, tok >> 31
        def done(t):
            self.w32(qh + 0x18, t); self.w32(td + 8, t)
        def fail(bits): done((tok & ~0x0C80) | 0x40 | bits)
        if addr != dev.addr or eps != dev.speed: return fail(8)
        moved, data = n, b''
        if ep == 0:
            if pid == 2: dev.setup(bytes(self.u.mem_read(buf, 8)))
            else:
                if dev.pending is None: return fail(0)
                if pid == 1:
                    data = dev.pending[:n]; moved = len(data); dev.pending = dev.pending[moved:]
                    if data: self.u.mem_write(buf, data)
                if dev.status_addr is not None and n == 0:
                    dev.addr = dev.status_addr; dev.status_addr = None
        else:
            i = ep - 1
            if dev.errors: dev.errors -= 1; return fail(8)
            if dev.stall[i]: return fail(0)
            if not dev.configured or not dev.queue[i]: return                  # NAK
            data = dev.queue[i][0][:min(mps, n)]
            sent_tog = dev.tog[i]; dev.tog[i] ^= 1
            if len(dev.queue[i][0]) > len(data): dev.queue[i][0] = dev.queue[i][0][len(data):]
            else: dev.queue[i].pop(0)
            if sent_tog != toggle: return                                       # controller drops it
            self.u.mem_write(buf, data); moved = len(data)
            if moved == mps and n > moved:                                      # wants more packets
                self.w32(qh + 0x1C, buf + moved)
                self.w32(qh + 0x18, (tok & 0x0000FFFF) | ((toggle ^ 1) << 31) | ((n - moved) << 16))
                return
        left = n - moved
        done(((tok & ~0x7FFF0080) | (left << 16)) ^ (0x80000000 if ep else 0))
        alt = self.r32(qh + 0x14)
        if left and pid == 1 and not alt & 1: self.w32(qh + 0x10, alt)

    # ---- kernel functions
    def alloc(self, n):
        a = self.heap; self.heap += (n + 15) & ~15; return a
    def fmt(self, f, ap):
        def sub(m):
            nonlocal ap
            v = struct.unpack('<Q', self.u.mem_read(ap, 8))[0]; ap += 8
            spec, c = m.group(1), m.group(2)
            if c == 's': return self.cstr(v)
            if c == 'p': return '%016X' % v
            return ('%' + spec + c.replace('u', 'd')) % (v & 0xFFFFFFFF)
        return re.sub(r'%(0?\d*)([suXp])', sub, f)
    def cstr(self, a):
        b = b''
        while True:
            c = bytes(self.u.mem_read(a + len(b), 1))
            if c == b'\0': return b.decode('latin1')
            b += c
    def kernel(self, name, a):
        u = self.u
        if name == 'KeDelayExecutionThread':
            t = struct.unpack('<q', u.mem_read(a[2], 8))[0]
            self.advance(-t // 10000); return 0
        if name == '_vsnprintf':
            s = self.fmt(self.cstr(a[2]), a[3]).encode('latin1')[:a[1]]
            u.mem_write(a[0], s + b'\0'); return len(s)
        if name == 'ZwCreateFile':
            if a[7] == 0: self.log = ''
            u.mem_write(a[0], struct.pack('<Q', 4)); return 0
        if name == 'ZwWriteFile': self.log += u.mem_read(a[5], a[6] & 0xFFFFFFFF).decode('latin1'); return 0
        if name == 'RtlWriteRegistryValue':
            key = bytes(u.mem_read(a[2], 40)).decode('utf-16le', 'ignore').split('\0')[0]
            self.marks[key] = self.r32(a[4]); return 0
        if name == 'IoCreateDevice':
            d = self.alloc(0x200); self.devobj = d; u.mem_write(a[6], struct.pack('<Q', d)); return 0
        if name == 'PsCreateSystemThread':
            self.worker = (a[5], a[6]); u.mem_write(a[0], struct.pack('<Q', 8)); return 0
        if name == 'MmMapIoSpaceEx': assert a[0] == 0x078DB000; return MMIO
        if name == 'MmAllocateContiguousMemorySpecifyCache': assert a[2] < 0xC0000000; return DMA
        if name == 'MmGetPhysicalAddress': return a[0]
        if name == 'memset': u.mem_write(a[0], bytes([a[1] & 255]) * a[2]); return a[0]
        if name == 'memcpy': u.mem_write(a[0], bytes(u.mem_read(a[1], a[2]))); return a[0]
        if name == 'PsTerminateSystemThread': raise RuntimeError('driver thread terminated\n' + self.log)
        return 0

    def call(self, fn, *args, sp=STACK + 0x3F000):
        u = self.u
        for r, v in zip(XR, args): u.reg_write(r, v)
        u.reg_write(UC_ARM64_REG_SP, sp); u.reg_write(UC_ARM64_REG_LR, SENT)
        pc = fn
        while pc != SENT:
            u.emu_start(pc, SENT)
            pc = u.reg_read(UC_ARM64_REG_PC)
            if STUB <= pc < STUB + 0x1000:
                ret = self.kernel(self.names[(pc - STUB) // 8], [u.reg_read(r) for r in XR])
                pc = u.reg_read(UC_ARM64_REG_LR)
                u.reg_write(XR[0], ret & (2**64 - 1))
        return u.reg_read(XR[0])

    # ---- the helper side: IRPs into the driver's dispatch routine
    def irp(self, major, code=0, outlen=0):
        irp, sl, buf = HEAP + 0xF0000, HEAP + 0xF0400, HEAP + 0xF0800
        self.u.mem_write(irp, bytes(0xC00))
        self.u.mem_write(sl, bytes([major]))
        self.w32(sl + 8, outlen); self.w32(sl + 0x18, code)
        self.u.mem_write(irp + 0x18, struct.pack('<Q', buf))
        self.u.mem_write(irp + 0xB8, struct.pack('<Q', sl))
        fn = struct.unpack('<Q', self.u.mem_read(self.drv + 0x70 + 8 * major, 8))[0]
        ctx = self.u.context_save()
        st = self.call(fn, self.devobj, irp, sp=STACK + 0x10000)
        n = struct.unpack('<Q', self.u.mem_read(irp + 0x38, 8))[0]
        data = bytes(self.u.mem_read(buf, n))
        self.u.context_restore(ctx)
        assert st & 0xFFFFFFFF == 0, hex(st)
        return data

    def advance(self, ms):
        if ms > 5000: self.now += ms; return
        for _ in range(ms):
            self.now += 1
            self.hc_run()
            if self.helper and self.now % 5 == 0:
                d = self.irp(0x0E, 0x22E000, 64 * 9)
                self.got += [(self.now, d[i], d[i + 1:i + 9]) for i in range(0, len(d), 9)]
            while self.events and self.events[0][0] <= self.now:
                self.events.pop(0)[1]()

# ---------------------------------------------------------------- scenarios
class Stop(Exception): pass

def mouse_report(b, x, y, w, rid=0, extra=0):
    return (bytes([rid]) if rid else b'') + struct.pack('<Bhhb', b, x, y, w) + bytes(extra)

def decode(d): return struct.unpack('<Bhhb', d[:6])

def run(dev, script, helper_start=True):
    s = Sim()
    s.drv = s.alloc(0x150)
    assert s.call(s.entry, s.drv, 0) == 0
    def gen():
        it = script(s, dev)
        def step():
            try: delay = next(it)
            except StopIteration: raise Stop
            s.events.append((s.now + delay, step))
        return step
    def start():
        if helper_start: s.irp(0); s.helper = True
        gen()()
    s.events.append((40001, start))
    try: s.call(s.worker[0], s.worker[1])
    except Stop: pass
    assert not s.align, ('unaligned DMA access', s.align[:5])
    return s

def mouse(mps=8, rid=0, extra=0, speed=1, rd=None):
    return Device([dict(sub=1, proto=2, mps=mps, rd=rd if rd is not None else mouse_rd(rid, extra))], speed)

def expect(s, want, what):
    have = [decode(d) for _, k, d in s.got if k == 2]
    assert have == want, '%s: want %s got %s\n%s' % (what, want, have, s.log)
    s.got.clear()

def t_basic(s, d):
    s.dev = d; yield 1500
    assert 'mouse:' in s.log and d.protocol == [1], s.log
    for i in range(50):
        d.queue[0].append(mouse_report(1, -i, 300, -1)); yield 12
    yield 100
    expect(s, [(1, -i, 300, -1) for i in range(50)], 'movement')
    yield 10000                                   # long idle
    t = s.now; d.queue[0].append(mouse_report(0, 7, -7, 0)); yield 100
    assert s.got and s.got[0][0] - t <= 25, ('latency', s.got and s.got[0][0] - t)
    expect(s, [(0, 7, -7, 0)], 'after idle')
    assert s.enums == 1

def t_glitch(s, d):
    s.dev = d; yield 1500
    d.errors = 2; d.queue[0].append(mouse_report(0, 5, 5, 0)); yield 300
    expect(s, [(0, 5, 5, 0)], 'two transfer errors'); assert s.enums == 1

def t_stall(s, d):
    s.dev = d; yield 1500
    d.stall[0] = True; yield 1000
    assert d.cleared >= 1 and not d.stall[0], s.log
    d.queue[0].append(mouse_report(2, 1, 1, 0)); yield 300
    expect(s, [(2, 1, 1, 0)], 'after CLEAR_FEATURE'); assert s.enums == 1

def t_dead_endpoint(s, d):
    s.dev = d; yield 1500
    d.errors = 7; yield 4000
    assert s.enums == 2, (s.enums, s.log)
    s.got.clear(); d.queue[0].append(mouse_report(0, 9, 9, 0)); yield 300
    expect(s, [(0, 9, 9, 0)], 'after port reset')

def t_replug(s, d):
    s.dev = d; yield 1500
    d.queue[0].append(mouse_report(1, 0, 0, 0)); yield 100
    s.dev = None; yield 1500
    expect(s, [(1, 0, 0, 0), (0, 0, 0, 0)], 'button released on unplug')
    d.bus_reset(); s.dev = d; yield 2000
    d.queue[0].append(mouse_report(0, 3, 4, 0)); yield 100
    expect(s, [(0, 3, 4, 0)], 'after replug')

def t_lost_toggle(s, d):
    s.dev = d; yield 1500
    d.tog[0] ^= 1
    for x in (1, 2, 3): d.queue[0].append(mouse_report(0, x, 0, 0))
    yield 300
    expect(s, [(0, 2, 0, 0), (0, 3, 0, 0)], 'one report lost, then in step')

def t_long(s, d):                                 # report longer than the packet size
    s.dev = d; yield 1500
    for x in (11, 22, 33):
        d.queue[0].append(mouse_report(1, x, -x, 1, rid=2, extra=3)); yield 30
    yield 200
    expect(s, [(1, x, -x, 1) for x in (11, 22, 33)], '10-byte reports')

def t_far_wheel(s, d):                            # wheel sits in the second USB packet
    s.dev = d; yield 1500
    d.queue[0].append(struct.pack('<BBhh3xb', 2, 0, 6, 6, -1)); yield 200
    expect(s, [(0, 6, 6, -1)], 'wheel beyond byte 8')
    assert 'helper connected' in s.log and 'report len=10' in s.log, s.log

def t_gamepad(s, d):                              # absolute X/Y must not move the cursor
    s.dev = d; yield 1500
    d.queue[0].append(bytes([0, 200, 200])); yield 300
    assert not [g for g in s.got if g[1] == 2], s.got

def t_keyboard(s, d):
    s.dev = d; yield 1500
    assert d.protocol == [0], s.log
    down = bytes([2, 0, 4, 0, 0, 0, 0, 0])
    d.queue[0] += [down, bytes(8)]; yield 200
    assert [x for _, k, x in s.got if k == 1] == [down, bytes(8)], s.got

def t_combo(s, d):                                # receiver with keyboard + mouse
    s.dev = d; yield 2000
    d.queue[1].append(mouse_report(0, 4, 4, 0)); yield 100
    d.queue[0].append(bytes([0, 0, 5, 0, 0, 0, 0, 0])); yield 100
    assert [k for _, k, _ in s.got] == [2, 1], (s.got, s.log)

def t_no_helper(s, d):
    s.dev = d; yield 1500
    for i in range(300): d.queue[0].append(mouse_report(0, i, 0, 0))
    yield 6000
    s.irp(0); s.helper = True; yield 50
    assert not s.got, 'stale input replayed'

kbd = lambda: Device([dict(sub=1, proto=1, mps=8, rd=b'\x05\x01\x09\x06\xa1\x01\xc0')])
combo = lambda: Device([dict(sub=1, proto=1, mps=8, rd=b'\x05\x01\x09\x06\xa1\x01\xc0'),
                        dict(sub=1, proto=2, mps=8, rd=mouse_rd())], speed=0)
TESTS = [('mouse: enumerate, move, buttons, wheel, idle', mouse(), t_basic),
         ('transfer errors are retried', mouse(), t_glitch),
         ('stalled endpoint is cleared', mouse(), t_stall),
         ('dead endpoint resets the port', mouse(), t_dead_endpoint),
         ('unplug and replug', mouse(), t_replug),
         ('lost data toggle resyncs', mouse(), t_lost_toggle),
         ('report longer than 8 bytes', mouse(rid=2, extra=3), t_long),
         ('full-speed mouse', mouse(mps=16, speed=0), t_basic),
         ('wheel beyond the first 8 bytes', mouse(rd=mouse_rd(2, 0, 3)), t_far_wheel),
         ('gamepad is ignored', Device([dict(sub=0, proto=0, mps=8, rd=PAD_RD)]), t_gamepad),
         ('keyboard', kbd(), t_keyboard),
         ('keyboard+mouse receiver', combo(), t_combo),
         ('helper started late', mouse(), t_no_helper)]

fails = 0
for name, dev, script in TESTS:
    try:
        run(dev, script, helper_start=script is not t_no_helper)
        print('PASS', name)
    except Exception as e:
        fails += 1
        print('FAIL', name, '->', str(e)[:700])
print('%d/%d passed' % (len(TESTS) - fails, len(TESTS)))
sys.exit(1 if fails else 0)
