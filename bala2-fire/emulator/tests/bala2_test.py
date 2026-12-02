#!/usr/bin/env python3
"""Scripted test of the bala2-fire machine (native QEMU, QMP).

Usage: bala2_test.py <qemu> <rom dir> <flash image> <scenario>
Scenarios:
  ours      06-balance: lie, pick up upright, let go, balance 20 s, button B stops it
  official  M5Stack's bala2.bin: boots, finds the IMU and the base, runs 30 s
Prints PASS/FAIL lines and exits 1 on any failure.
"""
import json, os, re, socket, subprocess, sys, time

qemu, rom, image, scenario = sys.argv[1:5]
QMP = '/tmp/bala2-qmp.sock'
UART = '/tmp/bala2-uart.log'
for p in (QMP, UART):
    if os.path.exists(p):
        os.remove(p)
proc = subprocess.Popen([qemu, '-machine', 'bala2-fire', '-m', '4M', '-L', rom, '-nic', 'none',
                         '-display', 'none', '-drive', f'file={image},if=mtd,format=raw',
                         '-serial', f'file:{UART}', '-qmp', f'unix:{QMP},server=on,wait=off']
                        + os.environ.get('QEMU_EXTRA', '').split(),
                        stdout=subprocess.DEVNULL, stderr=open('/tmp/qemu-stderr.log', 'w'))
failed = False


def check(ok, text):
    global failed
    print(('PASS ' if ok else 'FAIL ') + text, flush=True)
    failed |= not ok


class Qmp:
    def __init__(self):
        for _ in range(100):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(QMP)
                break
            except OSError:
                time.sleep(0.1)
        self.f = self.s.makefile('rw')
        self.f.readline()
        self.cmd('qmp_capabilities')

    def cmd(self, name, **args):
        self.f.write(json.dumps({'execute': name, 'arguments': args}) + '\n')
        self.f.flush()
        while True:
            r = json.loads(self.f.readline())
            if 'return' in r or 'error' in r:
                return r

    def get(self, path, prop):
        return self.cmd('qom-get', path=path, property=prop).get('return')

    def set(self, path, prop, value):
        r = self.cmd('qom-set', path=path, property=prop, value=value)
        assert 'error' not in r, r


def uart():
    with open(UART, errors='replace') as f:
        return f.read()


def rows(text):
    """06-balance telemetry: t_ms,state,tilt,rate,speed,position,u,..."""
    out = []
    for line in text.splitlines():
        p = line.split(',')
        if len(p) >= 7 and re.fullmatch(r'\d+', p[0]) and re.fullmatch(r'\d', p[1]):
            try:
                out.append([float(x) for x in p[:7]])
            except ValueError:
                pass
    return out


def status(q):
    return json.loads(q.get('/machine/bala2', 'status'))


def wait_for(pred, secs):
    end = time.time() + secs
    while time.time() < end:
        if pred():
            return True
        time.sleep(0.5)
    return False


try:
    q = Qmp()
    # PHYS="body-l=0.07 motor-tau=0.05": try other model numbers.
    for kv in os.environ.get('PHYS', '').split():
        k, v = kv.split('=')
        q.set('/machine/bala2', k, int(v) if k == 'motor-delay-ms' else float(v))
    if scenario == 'ours':
        check(wait_for(lambda: 'gyro offset' in uart(), 60), 'firmware found the IMU and calibrated')
        check('sim' not in uart().split('gyro offset')[0][-200:] and wait_for(lambda: len(rows(uart())) > 50, 60),
              'control loop runs on real devices (telemetry)')
        st = status(q)
        check(abs(st['tilt'] - 45) < 0.5, f"lies on its front at boot (tilt {st['tilt']})")
        q.set('/machine/bala2', 'hold-angle', 0.0)
        q.set('/machine/bala2', 'held', True)
        check(wait_for(lambda: any(r[1] == 1 for r in rows(uart())[-20:]), 15),
              'picked up and held upright: firmware starts balancing (state 1)')
        n_before = len(rows(uart()))
        q.set('/machine/bala2', 'held', False)
        t0 = status(q)['t']
        worst = 0
        trace = []
        while status(q)['t'] - t0 < 20:
            if os.environ.get('TRACE') and status(q)['t'] - t0 < 3:
                trace.append(status(q))
            st = status(q)
            worst = max(worst, abs(st['tilt']))
            time.sleep(0.2)
        if os.environ.get('TRACE'):
            for r in rows(uart())[n_before - 10:n_before + 60]:
                print('ROW', r)
            for t in trace[:40]:
                print('PHY', t)
        st = status(q)
        check(worst < 15, f'let go: balances 20 s of guest time (worst tilt {worst:.1f} deg, x {st["x"]:.3f} m)')
        last = rows(uart())[-1]
        check(last[1] == 1, f'still in state balancing (state {last[1]:.0f})')
        q.set('/machine', 'button-b', True)
        time.sleep(1)
        q.set('/machine', 'button-b', False)
        check(wait_for(lambda: rows(uart())[-1][1] != 1, 10), 'button B stops it (state leaves balancing)')
        check(wait_for(lambda: abs(status(q)['tilt']) > 40, 10),
              f"motors off: it falls to the floor (tilt {status(q)['tilt']:.1f})")
        q.set('/machine', 'button-c', True)
        time.sleep(1)
        q.set('/machine', 'button-c', False)
        check(wait_for(lambda: 'au ' in uart() and '(button C)' in uart(), 10), 'button C toggles auto stand-up')
    elif scenario == 'official':
        # M5Stack's firmware opens Serial only after the IMU init, so the
        # checks look at the devices. Known: on a cold boot core 1 panics
        # once (also on the stock esp32 machine) and the chip restarts.
        check(wait_for(lambda: 'angle:' in uart(), 60), 'boots to setup() (prints its calibration)')
        # Lying at 45 deg (< 70), the PID drives the wheels only once the
        # IMU angle is known: motor commands prove the IMU FIFO path works.
        check(wait_for(lambda: status(q)['u'] != [0, 0], 30),
              f"reads the IMU and drives the motors through the base (u {status(q)['u']})")
        q.set('/machine/bala2', 'hold-angle', 0.0)
        q.set('/machine/bala2', 'held', True)
        time.sleep(3)
        q.set('/machine/bala2', 'held', False)
        t0 = status(q)['t']
        worst = 0
        while status(q)['t'] - t0 < 15:
            st = status(q)
            worst = max(worst, abs(st['tilt']))
            time.sleep(0.2)
        # Not a requirement (yet): M5Stack's law falls in our model, see the README.
        print(f'INFO held upright and let go: worst tilt {worst:.1f} deg in 15 s, {status(q)}')
        panics = uart().count('Guru Meditation')
        check(panics <= 1, f'no crash after the first boot ({panics} panic(s) in all)')
        check(proc.poll() is None, 'QEMU still running')
    print('--- UART: messages (not telemetry), last 25 ---')
    print('\n'.join([l for l in uart().splitlines() if not re.match(r'\d+,\d,', l)][-25:]))
finally:
    proc.kill()
sys.exit(1 if failed else 0)
