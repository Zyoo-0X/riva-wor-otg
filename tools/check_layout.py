import os, subprocess, ziglang
inc = os.path.join(os.path.dirname(ziglang.__file__), 'lib/libc/include/any-windows-any/ddk')
checks = [('DEVICE_OBJECT','Flags',0x30), ('DRIVER_OBJECT','MajorFunction',0x70),
          ('IRP','AssociatedIrp',0x18), ('IRP','IoStatus',0x30),
          ('IRP','Tail.Overlay.CurrentStackLocation',0xB8),
          ('IO_STACK_LOCATION','Parameters.DeviceIoControl.OutputBufferLength',8),
          ('IO_STACK_LOCATION','Parameters.DeviceIoControl.IoControlCode',0x18)]
code = '#include <ntddk.h>\n' + ''.join(
    '_Static_assert(__builtin_offsetof(%s,%s)==%d,"%s.%s");\n' % (s,f,o,s,f) for s,f,o in checks)
open('obj/layout.c','w').write(code)
subprocess.run(['python3','-m','ziglang','cc','-target','x86_64-windows-gnu','-c','-o','obj/layout.obj',
                '-isystem',inc,'obj/layout.c'], check=True)
# the same offsets in kmin.h
code = '#include "../driver/kmin.h"\n' + ''.join(
    '_Static_assert(offsetof(%s,%s)==%d,"%s.%s");\n' % (s,f.replace('Tail.Overlay.',''),o,s,f) for s,f,o in checks)
open('obj/layout_kmin.c','w').write(code)
subprocess.run(['python3','-m','ziglang','cc','-target','aarch64-windows-gnu','-c','-o','obj/layout_kmin.obj','obj/layout_kmin.c'], check=True)
print('layout OK')
