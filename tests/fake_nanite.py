"""Compiles fake_nanite.hlsl with the Windows SDK's own compiler into fake_nanite_shaders.h."""
import glob
import os
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DXC = sorted(glob.glob(r'C:\Program Files (x86)\Windows Kits\10\bin\10.*\x64\dxc.exe'))[-1]
MADE = [('kCull', 'InstanceCull', []), ('kCullBehind', 'InstanceCull', ['-DBEHIND=1']),
        ('kCullShadow', 'InstanceCullVSM', ['-DSHADOW=1']), ('kShade', 'MainCS', [])]

out = ['// Made by fake_nanite.py from fake_nanite.hlsl.', '#pragma once', '', 'namespace fake_nanite {', '']
with tempfile.TemporaryDirectory() as room:
    for name, entry, more in MADE:
        to = os.path.join(room, name)
        subprocess.run([DXC, '-T', 'cs_6_0', '-E', entry, '-Qstrip_debug', '-Qstrip_reflect', '-Fo', to, *more,
                        os.path.join(HERE, 'fake_nanite.hlsl')], check=True)
        code = open(to, 'rb').read()
        out.append(f'constexpr unsigned char {name}[] = {{')
        out += ['    ' + ','.join(map(str, code[i:i + 32])) + ',' for i in range(0, len(code), 32)]
        out += ['};', '']
out.append('}  // namespace fake_nanite')
open(os.path.join(HERE, 'fake_nanite_shaders.h'), 'w', newline='\n').write('\n'.join(out) + '\n')
