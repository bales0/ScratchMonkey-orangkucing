"""Exercise the real AVRDUDE against a loopback-only STK500v2 simulator."""
import argparse
import json
import re
import queue
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
CAPABILITIES_REQUEST = b'\x50\x80'
PDI_CAPABILITIES = b'\x50\x80\x00SM\x02\x01'

class Programmer:
    def __init__(self, signature, signature_address=0, *, xprog=True, fault=None, page_size=512,
                 capabilities=PDI_CAPABILITIES, allow_reset=False):
        self.signature = bytes(signature)
        self.memory = dict(enumerate(self.signature, signature_address))
        self.events = []
        self.xprog = xprog
        self.capabilities = capabilities
        self.allow_reset = allow_reset
        self.fault = fault
        self.mode = None
        self.page_size = page_size
        self.ee_page_size = 32
        self.page_buffer = {}
        self.commits = []
        self.error = None
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0))
        self.listener.listen(1)
        self.listener.settimeout(10)
        self.port = self.listener.getsockname()[1]
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    @staticmethod
    def read_exact(conn, count):
        data = b''
        while len(data) < count:
            chunk = conn.recv(count - len(data))
            if not chunk:
                raise EOFError
            data += chunk
        return data

    def serve(self):
        try:
            with self.listener:
                conn, _ = self.listener.accept()
                with conn:
                    conn.settimeout(10)
                    while True:
                        header = self.read_exact(conn, 5)
                        assert header[0] == 0x1b and header[4] == 0x0e
                        length = int.from_bytes(header[2:4], 'big')
                        assert 0 < length <= 275
                        packet = self.read_exact(conn, length + 1)
                        checksum = 0
                        for value in header + packet:
                            checksum ^= value
                        assert checksum == 0
                        reply = self.handle(packet[:-1])
                        if reply is None:
                            return  # simulate an acknowledgement lost after a write
                        response = bytes([0x1b, header[1]]) + len(reply).to_bytes(2, 'big') + b'\x0e' + reply
                        checksum = 0
                        for value in response:
                            checksum ^= value
                        framed = response + bytes([checksum])
                        conn.sendall(framed)
                        if self.fault == 'duplicate_ack' and packet[0:2] == b'\x50\x04':
                            conn.sendall(framed)  # stale ACK must not complete the next command
        except EOFError:
            pass
        except ConnectionResetError as exc:
            if not self.allow_reset:
                self.error = exc
        except Exception as exc:
            self.error = exc

    def handle(self, body):
        cmd = body[0]
        self.events.append(('command', cmd))
        if cmd == 1:
            return bytes([cmd, 0, 8]) + b'STK500_2'
        if cmd == 3:
            return bytes([cmd, 0, {0x90: 2, 0x91: 2, 0x92: 10, 0x94: 50, 0x95: 50, 0x98: 2}.get(body[1], 0)])
        if cmd == 0x51:
            self.events.append(('mode', body[1]))
            if not self.xprog:
                return bytes([cmd, 0xc9])
            self.mode = body[1]
            return bytes([cmd, 0])
        if cmd == 0x50:
            sub = body[1]
            self.events.append(('xprog', sub))
            if body == CAPABILITIES_REQUEST:
                return self.capabilities
            if sub == 7:
                self.events.append(('param', body[2], int.from_bytes(body[3:], 'big')))
                if self.fault == 'voltage_rejected' and body[2] in (0x80, 0x07):
                    return bytes([cmd, sub, 4])
                if body[2] == 5:
                    self.page_size = int.from_bytes(body[3:], 'big')
                if body[2] == 2:
                    self.ee_page_size = int.from_bytes(body[3:], 'big')
            elif sub == 5:
                address = int.from_bytes(body[3:7], 'big')
                count = int.from_bytes(body[7:9], 'big')
                if self.fault == 'short_read':
                    return bytes([cmd, sub, 0])
                if self.fault == 'wrong_subcommand':
                    return bytes([cmd, 4, 0])
                if self.fault == 'wrong_opcode':
                    return bytes([0x51, 0])
                data = bytes(self.memory.get(address + i, 0xff) for i in range(count))
                if self.fault == 'verify_corrupt' and 0x800000 <= address < 0x900000:
                    data = bytes([data[0] ^ 1]) + data[1:]
                return bytes([cmd, sub, 0]) + data
            elif sub == 4:
                address = int.from_bytes(body[4:8], 'big')
                count = int.from_bytes(body[8:10], 'big')
                data = body[10:]
                assert len(data) == count
                self.events.append(('write', body[2], address, count, body[3]))
                if self.fault in ('write_failed', 'write_collision', 'write_timeout'):
                    return bytes([cmd, sub, {'write_failed': 1, 'write_collision': 2, 'write_timeout': 3}[self.fault]])
                if self.fault == 'short_write':
                    return bytes([cmd, sub])
                if self.fault == 'lost_ack':
                    return None
                if self.mode == 0 and body[2] in (1, 2, 3, 6):
                    size = self.ee_page_size if body[2] == 3 else self.page_size
                    base = address & ~(size - 1)
                    assert address + count <= base + size, 'packet crosses a page boundary'
                    self.page_buffer.update((a % size, v) for a, v in enumerate(data, address))
                    if body[3] & 2:
                        self.commits.append((body[2], base))
                        for i in range(size):
                            old = 0xff if body[3] & 1 else self.memory.get(base + i, 0xff)
                            self.memory[base + i] = old & self.page_buffer.get(i, 0xff)
                        self.page_buffer.clear()
                else:
                    self.memory.update(enumerate(data, address))
            elif sub == 3:
                self.events.append(('erase', body[2], int.from_bytes(body[3:7], 'big')))
            elif sub == 2:
                self.mode = None
                self.page_buffer.clear()
            elif sub == 1 and self.fault == 'enter_failed':
                return bytes([cmd, sub, 3])
            elif sub != 1:
                raise AssertionError(f'unexpected XPROG command {sub:#x}')
            return bytes([cmd, sub, 0])
        if cmd == 0x1b:
            return bytes([cmd, 0, self.signature[body[4]], 0])
        if cmd in (0x2b, 0x3b):
            return bytes([cmd, 0, self.signature[body[1]]])
        if cmd in (2, 4, 6, 0x10, 0x11, 0x20, 0x21, 0x2d, 0x30, 0x31):
            return bytes([cmd, 0])
        raise AssertionError(f'unexpected command {body.hex()}')

    def finish(self):
        self.thread.join(3)
        assert not self.thread.is_alive(), 'simulator did not close'
        if self.error:
            raise AssertionError(f'simulator: {self.error!r}')


class FirmwareProgrammer(Programmer):
    """Forward every request to the real firmware, with mocked electrical IO."""
    def __init__(self, signature, signature_address=0, *, protocol, trace_path=None,
                 bridge_executable=None, **kwargs):
        self.trace_path = trace_path
        if trace_path:
            trace_path.write_text('')
        self.process = subprocess.Popen(
            [str(bridge_executable or ROOT / '.pio/tests-host/firmware_tests.exe'), '--bridge', protocol],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        super().__init__(signature, signature_address, **kwargs)

    def exchange(self, body):
        self.process.stdin.write(len(body).to_bytes(2, 'big') + body)
        self.process.stdin.flush()
        result = queue.Queue()
        def read_reply():
            try:
                header = self.process.stdout.read(2)
                assert len(header) == 2, 'firmware bridge closed'
                count = int.from_bytes(header, 'big')
                reply = self.process.stdout.read(count)
                assert len(reply) == count, 'short firmware bridge reply'
                result.put(reply)
            except Exception as exc:
                result.put(exc)
        threading.Thread(target=read_reply, daemon=True).start()
        try:
            reply = result.get(timeout=5)
        except queue.Empty:
            self.process.kill()
            self.process.wait()
            raise AssertionError(f'firmware bridge timeout: request={body.hex()} events={self.events}')
        if isinstance(reply, Exception):
            raise reply
        return reply

    def handle(self, body):
        self.events.append(('command', body[0]))
        self.events.append(('request', body.hex()))
        if self.trace_path:
            with self.trace_path.open('a') as trace:
                trace.write('TX ' + body.hex() + '\n')
        reply = self.exchange(body)
        if self.trace_path:
            with self.trace_path.open('a') as trace:
                trace.write('RX ' + reply.hex() + '\n')
        if self.fault == 'lost_unlock_ack' and body == b'\x50\x01' and reply == b'\x50\x01\x00':
            return None
        return reply

    def finish(self):
        try:
            super().finish()
            metrics = self.exchange(b'')
            self.commit_count = int.from_bytes(metrics[:4], 'big')
            self.hv_pulses = int.from_bytes(metrics[4:], 'big')
            self.process.stdin.close()
            self.process.wait(timeout=3)
            assert self.process.returncode == 0, self.process.stderr.read().decode(errors='replace')
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--avrdude', type=Path, default=ROOT / '.pio/tools/avrdude/install/bin/avrdude.exe')
    parser.add_argument('--config', type=Path, default=ROOT / '.pio/tools/avrdude/install/etc/avrdude.conf')
    parser.add_argument('--legacy-avrdude', type=Path, help='Pre-A1 binary for historical TPI regression cases')
    parser.add_argument('--legacy-config', type=Path)
    parser.add_argument('--legacy-firmware-tests', type=Path, help='Pre-A1 native firmware bridge')
    parser.add_argument('--tpi-simulation-bridge', type=Path,
                        help='Native firmware mock built with run_tests.py --tpi-simulation')
    parser.add_argument('--updi-simulation-bridge', type=Path,
                        help='Native firmware mock built with run_tests.py --updi-simulation')
    parser.add_argument('--updi-hv-simulation-bridge', type=Path,
                        help='Native adapter mock built with run_tests.py --updi-hv-simulation')
    args = parser.parse_args()
    if bool(args.legacy_avrdude) != bool(args.legacy_config):
        parser.error('--legacy-avrdude and --legacy-config must be provided together')
    build = ROOT / '.pio/tests-host'
    build.mkdir(parents=True, exist_ok=True)
    report_dir = ROOT / '.pio/stabilization'
    report_dir.mkdir(parents=True, exist_ok=True)
    case_results = []
    listing = subprocess.run([str(args.avrdude), '-C', str(args.config), '-c', '?'],
                             capture_output=True, timeout=10)
    names = re.findall(r'^\s+(\S+)\s+=', (listing.stdout + listing.stderr).decode(errors='replace'), re.M)
    assert names and names == sorted(names, key=lambda value: (value.casefold(), value))
    assert set(name for name in names if name.startswith('scratchmonkey')) == {
        'scratchmonkey', 'scratchmonkey_pp', 'scratchmonkey_hvsp', 'scratchmonkey_tpi',
        'scratchmonkey_hvtpi', 'scratchmonkey_pdi', 'scratchmonkey_updi', 'scratchmonkey_hvupdi',
    }
    print('PASS programmer list sorted by short ID, including aliases')

    def exercise(name, profile, part, signature, signature_address=0, operations=(), extra_config=None,
                 *, expected_success=True, factory=Programmer, legacy=False, **options):
        print(f'RUN {name}', flush=True)
        started = time.monotonic()
        simulator = factory(signature, signature_address, **options)
        executable, config = (args.legacy_avrdude, args.legacy_config) if legacy else (args.avrdude, args.config)
        cmd = [str(executable), '-C', str(config), '-c', profile, '-p', part,
               '-P', f'net:127.0.0.1:{simulator.port}', '-D', *operations]
        if extra_config:
            cmd += ['-C', '+' + str(extra_config)]
        try:
            result = subprocess.run(cmd, capture_output=True, timeout=20)
        except subprocess.TimeoutExpired as exc:
            detail = (exc.stdout or b'') + (exc.stderr or b'')
            raise AssertionError(f'{name} timeout; events={simulator.events}; server={simulator.error!r}\n{detail.decode(errors="replace")}') from exc
        simulator.finish()
        log = result.stdout.decode(errors='replace') + result.stderr.decode(errors='replace')
        (build / f'{name}.log').write_text(log, encoding='utf-8')
        passed = (result.returncode == 0) == expected_success
        case_results.append(dict(name=name, profile=profile, target=part, command=cmd,
                                 expected='success' if expected_success else 'clear failure',
                                 actual_exit=result.returncode, status='PASS' if passed else 'FAIL',
                                 elapsed_seconds=round(time.monotonic() - started, 3),
                                 evidence='SIMULATED', client='baseline' if legacy else 'current',
                                 model='compiled firmware + SPI/GPIO' if factory is FirmwareProgrammer else 'protocol/NVM simulator'))
        (report_dir / 'xprog-matrix.json').write_text(json.dumps(case_results, indent=2) + '\n')
        assert passed, f'{name}:\n{log}'
        exercise.simulator = simulator
        return simulator.events

    for profile, part, signature, enter in (
        ('stk500v2', 'm32', (0x1e, 0x95, 0x02), 0x10),
        ('stk500pp', 'm32', (0x1e, 0x95, 0x02), 0x20),
        ('scratchmonkey_pp', 'm32', (0x1e, 0x95, 0x02), 0x20),
        ('stk500hvsp', 't85', (0x1e, 0x93, 0x0b), 0x30),
        ('stk500v2', 't13', (0x1e, 0x90, 0x07), 0x10),
        ('stk500', 't13', (0x1e, 0x90, 0x07), 0x10),
        ('scratchmonkey', 't13', (0x1e, 0x90, 0x07), 0x10),
        ('stk500hvsp', 't13', (0x1e, 0x90, 0x07), 0x30),
        ('scratchmonkey_hvsp', 't13', (0x1e, 0x90, 0x07), 0x30),
    ):
        events = exercise(f'{profile}_{part}', profile, part, signature)
        assert ('command', enter) in events
        assert not any(e[0] in ('mode', 'xprog') for e in events), profile
        if enter == 0x10:
            assert ('command', 0x30) not in events and ('command', 0x20) not in events
        print(f'PASS {profile}/{part}: explicitly selected programming path')

    with tempfile.TemporaryDirectory(dir=build) as directory:
        fixture = Path(directory) / 'data.bin'
        fixture.write_bytes(bytes(range(256)) * 2 + bytes(range(88)))
        events = exercise('pdi', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c), 0x1000090,
                          ('-U', f'flash:w:{fixture}:r'))
        assert events.index(('xprog', 0x80)) < events.index(('mode', 0)) < events.index(('xprog', 1))
        assert ('param', 5, 512) in events
        assert ('param', 2, 32) in events
        writes = [e for e in events if e[0] == 'write']
        assert len(writes) == 4 and all(0 < e[3] <= 256 for e in writes), writes
        assert [e[4] for e in writes] == [0, 2, 0, 2], writes
        assert len(exercise.simulator.commits) == 2
        print('PASS PDI: real page buffer, exactly two commits for 600 bytes, write/verify')

        # Test 32..512-byte pages through real AVRDUDE using inherited parts.
        overlay = Path(directory) / 'pages.conf'
        for size in (32, 64, 128, 256, 512):
            overlay.write_text(f'part parent "x128a1"\n id = "xpage";\n'
                               f' memory "flash"\n page_size = {size};\n ;\n;\n', encoding='utf-8')
            fixture.write_bytes(bytes(range(256)) * 2 + bytes(range(88)))
            exercise(f'pdi_page_{size}', 'scratchmonkey_pdi', 'xpage', (0x1e, 0x97, 0x4c), 0x1000090,
                     ('-U', f'flash:w:{fixture}:r'), extra_config=overlay)
            assert len(exercise.simulator.commits) == (600 + size - 1) // size
        print('PASS PDI: page sizes 32/64/128/256/512 with final partial page')

        # Sparse input spanning the application/boot boundary, above 64 KiB.
        boundary = Path(directory) / 'boundary.hex'
        records = []
        upper = None
        for address in range(0x1ff00, 0x20158, 16):
            if upper != address >> 16:
                upper = address >> 16
                record = bytes([2, 0, 0, 4]) + upper.to_bytes(2, 'big')
                records.append(':' + (record + bytes([-sum(record) & 255])).hex().upper())
            data = bytes((address + i) & 255 for i in range(min(16, 0x20158-address)))
            record = bytes([len(data), (address >> 8) & 255, address & 255, 0]) + data
            records.append(':' + (record + bytes([-sum(record) & 255])).hex().upper())
        boundary.write_text('\n'.join(records + [':00000001FF']) + '\n', encoding='ascii')
        exercise('pdi_app_boot', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c), 0x1000090,
                 ('-U', f'flash:w:{boundary}:i'))
        assert exercise.simulator.commits == [(1, 0x81fe00), (2, 0x820000)]
        print('PASS PDI: application/boot boundary uses separate page types and commits')

        for fault in ('short_read', 'wrong_subcommand', 'wrong_opcode', 'write_failed', 'write_collision', 'write_timeout',
                      'short_write', 'verify_corrupt', 'lost_ack'):
            exercise(f'error_{fault}', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c), 0x1000090,
                     ('-U', f'flash:w:{fixture}:r'), expected_success=False, fault=fault)
            if fault == 'lost_ack':
                assert sum(e[0] == 'write' for e in exercise.simulator.events) == 1
            else:
                assert ('xprog', 2) in exercise.simulator.events, 'failed operation omitted XPROG LEAVE'
        print('PASS XPROG: truncated/mismatched replies, timeout, failed verify and lost ACK return failure')

        exercise('duplicate_ack', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c), 0x1000090,
                 ('-U', f'flash:w:{fixture}:r'), fault='duplicate_ack')
        assert len(exercise.simulator.commits) == 2
        print('PASS XPROG: duplicate ACK does not replay writes or complete a different command')

        # SETMODE succeeds on some legacy firmware without the new electrical contract.
        for name, response in (
            ('legacy', b'\x50\x80\x01'),
            ('short', PDI_CAPABILITIES[:-1]),
            ('extra', PDI_CAPABILITIES + b'\x00'),
            ('wrong_magic', b'\x50\x80\x00XX\x02\x01'),
            ('prior_contract', b'\x50\x80\x00SM\x01\x01'),
            ('missing_pdi', b'\x50\x80\x00SM\x02\x00'),
        ):
            events = exercise(f'capabilities_{name}', 'scratchmonkey_pdi', 'x128a1',
                              (0x1e, 0x97, 0x4c), operations=('-n',),
                              expected_success=False, capabilities=response, allow_reset=name == 'extra')
            assert [e[1] for e in events if e[0] == 'xprog'] == [0x80], events
            assert not any(e[0] == 'mode' or e in [('command', 0x10), ('command', 0x02)]
                           for e in events), events

        if args.legacy_firmware_tests:
            events = exercise('legacy_firmware_pdi', 'scratchmonkey_pdi', 'x128a1', (0, 0, 0),
                              operations=('-F', '-n'), expected_success=False,
                              factory=FirmwareProgrammer, protocol='pdi',
                              bridge_executable=args.legacy_firmware_tests)
            requests = [e[1] for e in events if e[0] == 'request' and e[1][:2] in ('50', '51', '10', '02')]
            assert requests == ['5080'], events

        for profile, part, model, wire_mode, param, voltage, opposite in (
            ('scratchmonkey_tpi', 't10', 'tpi', 2, 0x80, 0, 0x04),
            ('scratchmonkey_hvtpi', 't10', 'tpi', 2, 0x80, 1, 0x02),
            ('scratchmonkey_updi', 't1616', 'isp', 3, 0x07, 0, 0x10),
            ('scratchmonkey_hvupdi', 't1616', 'isp', 3, 0x07, 1, 0x08),
        ):
            events = exercise(f'blocked_{profile}', profile, part, (0, 0, 0),
                              operations=('-n',), expected_success=False,
                              factory=FirmwareProgrammer, protocol=model)
            assert [e[1] for e in events if e[0] == 'request' and e[1].startswith('50')] == ['5080']
            assert not any(e in events for e in (('command', 0x10), ('command', 0x51), ('command', 0x02)))
            events = exercise(f'opposite_voltage_{profile}', profile, part, (0, 0, 0),
                              operations=('-F', '-n'), expected_success=False,
                              capabilities=PDI_CAPABILITIES[:-1] + bytes([opposite]))
            assert [e[1] for e in events if e[0] == 'xprog'] == [0x80] and not any(e[0] == 'mode' for e in events)
            for fault in ('enter_failed', 'voltage_rejected'):
                events = exercise(f'negotiation_{profile}_{fault or "staged"}', profile, part, (0, 0, 0),
                                  operations=('-F', '-e', '-n'), expected_success=False, fault=fault,
                                  capabilities=PDI_CAPABILITIES[:-1] + b'\x1f')
                expected = [0x80, 7, 1, 2] if fault == 'enter_failed' else [0x80, 7, 2]
                params = [('mode', wire_mode), ('param', param, voltage)]
                if profile == 'scratchmonkey_hvupdi' and fault == 'enter_failed':
                    expected.insert(2, 7)
                    params.append(('param', 0x81, 0x1e9421))
                assert [e[1] for e in events if e[0] == 'xprog'] == expected, events
                assert [e for e in events if e[0] in ('mode', 'param')] == params, events
                assert not any(e in events for e in (('command', 0x10), ('command', 0x02))), events

        def reject_before_connect(name, profile, part, options, expected_error):
            with socket.socket() as listener:
                listener.bind(('127.0.0.1', 0))
                listener.listen()
                listener.setblocking(False)
                command = [str(args.avrdude), '-C', str(args.config), '-c', profile,
                           '-p', part, '-P', f'net:127.0.0.1:{listener.getsockname()[1]}', *options, '-n']
                result = subprocess.run(command, capture_output=True, timeout=10)
                error = result.stderr.decode(errors='replace')
                (build / f'{name}.log').write_text(error, encoding='utf-8')
                assert result.returncode != 0 and expected_error in error, error
                try:
                    connection, _ = listener.accept()
                except BlockingIOError:
                    pass
                else:
                    connection.close()
                    raise AssertionError(f'{name} opened the connection')
                case_results.append(dict(name=name, command=command, expected=expected_error,
                                         actual_exit=result.returncode, status='PASS', evidence='SIMULATED'))

        for profile, part in (
            ('stk500v2', 't10'),
            ('scratchmonkey', 'x128a1'),
            ('scratchmonkey_pdi', 't13'),
            ('scratchmonkey_updi', 't10'),
        ):
            reject_before_connect(f'incompatible_{profile}', profile, part, ('-F',),
                                  'no programming modes in common')
        reject_before_connect('abbreviated_scratchmonkey', 'scratchmonkey_pd', 'x128a1',
                              (), 'cannot find programmer id')
        reject_before_connect('conflicting_hvupdi_option', 'scratchmonkey_updi', 't1616',
                              ('-x', 'hvupdi'), 'invalid extended parameter -x hvupdi')

        # A part advertising both modes must still take the profile's exact PDI path.
        overlay.write_text('part parent "x128a1"\n id = "smdual";\n'
                           ' prog_modes = PM_TPI | PM_PDI;\n;\n', encoding='utf-8')
        events = exercise('explicit_pdi_dual_mode', 'scratchmonkey_pdi', 'smdual', (0x1e, 0x97, 0x4c),
                          0x1000090, ('-n',), extra_config=overlay)
        assert [e[1] for e in events if e[0] == 'mode'] == [0]
        events = exercise('pdi_dry_run', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c),
                          0x1000090, ('-v', '-n', '-U', f'flash:w:{fixture}:r'))
        assert not any(e[0] in ('erase', 'write') for e in events), events
        exercise('pdi_terminal_signature', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c),
                 0x1000090, ('-T', 'sig'))
        events = exercise('pdi_explicit_erase', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c),
                          0x1000090, ('-e',))
        assert [e for e in events if e[0] == 'erase'] == [('erase', 1, 0)]
        print('PASS exact profiles, gated firmware, capability/status checks and no fallback')

        if args.tpi_simulation_bridge:
            tpi_data = Path(directory) / 'tpi-flash.bin'
            tpi_fuse = Path(directory) / 'tpi-fuse.bin'
            tpi_data.write_bytes(bytes((0x12, 0x34, 0x56, 0x78)))
            tpi_fuse.write_bytes(bytes((0xfe,)))
            for profile, voltage in (('scratchmonkey_tpi', 0), ('scratchmonkey_hvtpi', 1)):
                events = exercise(f'firmware_{profile}', profile, 't10', (0x1e, 0x90, 0x03), 0x3fc0,
                                  ('-e', '-U', f'flash:w:{tpi_data}:r', '-U', f'fuse:w:{tpi_fuse}:r'),
                                  factory=FirmwareProgrammer, protocol='tpi',
                                  bridge_executable=args.tpi_simulation_bridge)
                packets = [event[1] for event in events if event[0] == 'request']
                assert packets.index('5080') < packets.index('5102') < packets.index(f'500780{voltage:02x}') < packets.index('5001')
                assert packets.count('5001') == 1 and packets.count('5002') == 1
                assert len([p for p in packets if p.startswith('500301')]) == 1
                assert len([p for p in packets if p.startswith('500309')]) == 1
                assert any(p.startswith('500401') for p in packets)
                assert any(p.startswith('500404') for p in packets)
                assert not any(p.startswith('02') for p in packets)
            print('PASS explicit TPI LV/HV with real AVRDUDE and compiled firmware: erase, Flash/fuse, readback')
        else:
            print('SKIP explicit TPI end-to-end: native simulator bridge not supplied')

        if args.updi_simulation_bridge:
            updi_data = Path(directory) / 'updi-data.bin'
            updi_data.write_bytes(bytes(range(37)))
            for part, model in (('t202', 'tiny0'), ('t1616', 'tiny1'), ('m4809', 'mega0')):
                events = exercise(f'updi_{part}_verify', 'scratchmonkey_updi', part, (0, 0, 0),
                                  operations=('-e', '-U', f'flash:w:{updi_data}:r',
                                              '-U', f'eeprom:w:{updi_data}:r',
                                              '-U', 'fuse0:w:0x02:m'),
                                  factory=FirmwareProgrammer, protocol=f'updi-{model}',
                                  bridge_executable=args.updi_simulation_bridge)
                packets = [event[1] for event in events if event[0] == 'request']
                assert packets.index('5080') < packets.index('5103') < packets.index('50070700') < packets.index('5001')
                assert packets.index('5001') < packets.index('5007061000') < packets.index('500508000000000020')
                assert packets.count('5001') == 1 and packets.count('5002') == 1
                assert exercise.simulator.commit_count == 1
                assert not any(p.startswith(('02', '10', '20', '30', '50070801')) for p in packets)
            for name, options, successful, erased in (
                ('locked_read', ('-U', 'signature:r:-:h'), False, 0),
                ('locked_dry_run', ('-e', '-n'), False, 0),
                ('locked_explicit', ('-e',), True, 1),
                ('locked_lost_ack', ('-e',), False, 1),
                ('locked_lost_transport', ('-e',), False, 1),
                ('nvm2', ('-F', '-e'), False, 0),
            ):
                events = exercise(f'updi_{name}', 'scratchmonkey_updi', 't1616', (0, 0, 0),
                                  operations=options, expected_success=successful, factory=FirmwareProgrammer,
                                  protocol=f'updi-tiny1-{name}', bridge_executable=args.updi_simulation_bridge,
                                  fault='lost_unlock_ack' if name == 'locked_lost_transport' else None)
                packets = [event[1] for event in events if event[0] == 'request']
                assert packets.count('50070801') == erased and exercise.simulator.commit_count == erased
                assert not any(p.startswith('500301') for p in packets)
                if name == 'locked_lost_transport':
                    assert packets.count('5001') == 2, packets
            print('PASS explicit UPDI LV through AVRDUDE, compiled firmware, 8E2 and NVM0 model')
        else:
            print('SKIP UPDI LV end-to-end: native simulator bridge not supplied')

        if args.updi_hv_simulation_bridge:
            data = Path(directory) / 'hvupdi-data.bin'
            data.write_bytes(bytes(range(37)))
            for name, profile, part, model, options, success, pulses, erases, fault in (
                ('verify', 'scratchmonkey_hvupdi', 't1616', 'tiny1',
                 ('-e', '-U', f'flash:w:{data}:r', '-U', 'fuse0:w:0x02:m'), True, 1, 1, None),
                ('locked', 'scratchmonkey_hvupdi', 't1616', 'tiny1-locked',
                 ('-e',), False, 1, 0, None),
                ('lost_enter', 'scratchmonkey_hvupdi', 't1616', 'tiny1',
                 ('-U', 'signature:r:-:h'), False, 1, 0, 'lost_unlock_ack'),
                ('lost_erase', 'scratchmonkey_hvupdi', 't1616', 'tiny1-lost_ack',
                 ('-e',), False, 1, 1, None),
                ('missing_adapter', 'scratchmonkey_hvupdi', 't1616', 'tiny1-missing',
                 ('-n',), False, 0, 0, None),
                ('dedicated_pin', 'scratchmonkey_hvupdi', 'm4809', 'mega0',
                 ('-F', '-e'), False, 0, 0, None),
                ('second_shared_pin', 'scratchmonkey_hvupdi', 't202', 'tiny0',
                 ('-U', 'signature:r:-:h'), True, 1, 0, None),
                ('signature_mismatch', 'scratchmonkey_hvupdi', 't202', 'tiny1',
                 ('-F', '-e'), False, 1, 0, None),
                ('no_lv_fallback', 'scratchmonkey_updi', 't1616', 'tiny1',
                 ('-U', 'signature:r:-:h'), False, 0, 0, None),
            ):
                events = exercise(f'hvupdi_{name}', profile, part, (0, 0, 0),
                                  operations=options, expected_success=success, factory=FirmwareProgrammer,
                                  protocol=f'updi-hv-{model}', fault=fault,
                                  bridge_executable=args.updi_hv_simulation_bridge)
                packets = [event[1] for event in events if event[0] == 'request']
                assert exercise.simulator.hv_pulses == pulses and exercise.simulator.commit_count == erases
                assert not any(p.startswith(('02', '10', '20', '30', '50070801')) for p in packets)
                if name == 'dedicated_pin':
                    assert not any(p.startswith(('50', '51')) for p in packets), packets
                elif name == 'no_lv_fallback':
                    assert packets.count('50070700') == 1 and '50070701' not in packets, packets
                else:
                    assert packets.index('5080') < packets.index('5103') < packets.index('50070701')
                    signature = '1e9123' if part == 't202' else '1e9421'
                    assert packets.index('50070701') < packets.index('500781' + signature) < packets.index('5001')
                    assert packets.count('5001') == 1, packets
                    assert packets.count('50030100000000') == erases, packets
            print('PASS explicit UPDI HV: real AVRDUDE, one modeled pulse, locked/unsupported targets and lost ACK')
        else:
            print('SKIP UPDI HV end-to-end: native adapter bridge not supplied')

        events = exercise('original_stk500_isp', 'stk500v2', 't13', (0x1e, 0x90, 7), xprog=False)
        assert ('command', 0x10) in events and not any(e[0]=='mode' for e in events)
        print('PASS original STK500: ISP without XPROG probe')

        exercise('firmware_pdi', 'scratchmonkey_pdi', 'x128a1', (0x1e, 0x97, 0x4c), 0x1000090,
                 ('-U', f'flash:w:{fixture}:r'), factory=FirmwareProgrammer, protocol='pdi')
        assert exercise.simulator.commit_count == 2
        print('PASS real AVRDUDE -> compiled firmware -> SPI -> NVM buffer: PDI 512B pages and verify')

        if args.legacy_avrdude:
            fixture.write_bytes(b'\xfe')
            events = exercise('tpi', 'stk500v2', 't10', (0x1e, 0x90, 0x03), 0x3fc0,
                              ('-U', f'fuse:w:{fixture}:r'), legacy=True)
            assert ('mode', 2) in events
            erase = next(i for i, e in enumerate(events) if e[0:2] == ('erase', 9))
            write = next(i for i, e in enumerate(events) if e[0:2] == ('write', 4))
            assert erase < write
            print('PASS TPI: XPROG, configuration erase before byte fuse write and verification')

            if args.legacy_firmware_tests:
                exercise('legacy_firmware_tpi', 'stk500v2', 't10', (0x1e, 0x90, 0x03), 0x3fc0,
                         ('-U', f'fuse:w:{fixture}:r'), factory=FirmwareProgrammer, protocol='tpi',
                         bridge_executable=args.legacy_firmware_tests, legacy=True)
                print('PASS historical AVRDUDE + firmware TPI: fuse write and verify')
            else:
                print('SKIP historical compiled TPI firmware: no pre-A3 firmware bridge supplied')

            # A synthetic full-page configuration region exercises the other callback.
            overlay = Path(directory) / 'paged.conf'
            overlay.write_text('part parent "t10"\n id = "t10paged";\n memory "fuse"\n size = 16;\n page_size = 16;\n ;\n;\n', encoding='utf-8')
            fixture.write_bytes(b'\xfe' + b'\xff' * 15)
            events = exercise('tpi_paged', 'stk500v2', 't10paged', (0x1e, 0x90, 0x03), 0x3fc0,
                              ('-U', f'fuse:w:{fixture}:r'), extra_config=overlay, legacy=True)
            erase = next(i for i, e in enumerate(events) if e[0:2] == ('erase', 9))
            write = next(i for i, e in enumerate(events) if e[0:2] == ('write', 4))
            assert erase < write
            print('PASS TPI: configuration erase before paged fuse write and verification')

        else:
            print('SKIP historical TPI host regressions: pre-A1 AVRDUDE not supplied')

if __name__ == '__main__':
    main()
