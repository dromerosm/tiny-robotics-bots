#!/usr/bin/env python3
"""Debug helper: sample both CPU PCs over QMP while the robot balances."""
import json, os, re, socket, subprocess, sys, time
qemu, rom, image, extra = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
QMP = '/tmp/s-qmp.sock'
p = subprocess.Popen([qemu, '-machine', 'bala2-fire', '-m', '4M', '-L', rom, '-display', 'none',
                      '-drive', f'file={image},if=mtd,format=raw', '-serial', 'file:/tmp/s-uart.log',
                      '-qmp', f'unix:{QMP},server=on,wait=off'] + extra,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1)
s = socket.socket(socket.AF_UNIX); s.connect(QMP); f = s.makefile('rw'); f.readline()
def cmd(n, **a):
    f.write(json.dumps({'execute': n, 'arguments': a}) + '\n'); f.flush()
    while True:
        r = json.loads(f.readline())
        if 'return' in r or 'error' in r: return r
cmd('qmp_capabilities')
time.sleep(25)
cmd('qom-set', path='/machine/bala2', property='held', value=True)
time.sleep(4)
cmd('qom-set', path='/machine/bala2', property='held', value=False)
for i in range(1500):
    out = cmd('human-monitor-command', **{'command-line': 'info registers -a'})['return']
    pcs = re.findall(r'PC=([0-9a-f]{8})', out)
    print('S', ' '.join(pcs))
p.kill()
