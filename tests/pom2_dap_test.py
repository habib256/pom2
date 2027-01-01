# SPDX-License-Identifier: GPL-3.0-or-later
"""Run with python3 tests/pom2_dap_test.py. No emulator required."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock

ADAPTER = Path(__file__).resolve().parents[1] / 'tools' / 'vscode-pom2'
sys.path.insert(0, str(ADAPTER))
from pom2_dap import Adapter, path_key


def packet(command, seq):
    data = json.dumps(dict(type='request', seq=seq, command=command)).encode()
    return f'Content-Length: {len(data)}\r\n\r\n'.encode() + data


class DapTest(unittest.TestCase):
    def test_disconnect_with_open_pipe(self):
        for command in ('disconnect', 'terminate'):
            with subprocess.Popen([sys.executable, ADAPTER / 'pom2_dap.py'], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
                proc.stdin.write(packet('initialize', 1) + packet(command, 2))
                proc.stdin.flush()
                # Wait before closing stdin, as editors do: a daemon reader
                # still blocked on sys.stdin would hold its buffered lock
                # during Python 3.14 finalization.
                try:
                    code = proc.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    raise
                self.assertEqual(code, 0, proc.stderr.read())
                self.assertIn(b'"terminated"', proc.stdout.read())

    def test_banks(self):
        with tempfile.TemporaryDirectory() as tmp:
            symbols = Path(tmp) / 'program.p2map'
            symbols.write_text('main:$0800-$0801 "a.s" 4\naux0:$0800 "b.s" 6\n'
                               'main:$0820 "a.s" 8\naux0:$0820 "a.s" 8\n')
            a = Adapter()
            a.call = Mock()
            a.start('attach', dict(symbols=str(symbols)))
            self.assertEqual(a.position(dict(pc=2048, pc_bank='main'))[1], 4)
            self.assertEqual(a.position(dict(pc=2048, pc_bank='aux0'))[1], 6)
            a.breakpoints(dict(source=dict(path=str(Path(tmp)/'a.s')), breakpoints=[dict(line=8)]))
            self.assertEqual(set(a.owned), {('main', 2080), ('aux0', 2080)})
            a.breakpoints(dict(source=dict(path=str(Path(tmp)/'a.s'))))
            self.assertFalse(a.owned)

    def test_language_card_high_ram(self):
        # lc1/lc2 at $E000 up name the shared 8 KB, reported as lc0.
        with tempfile.TemporaryDirectory() as tmp:
            symbols = Path(tmp) / 'program.p2map'
            symbols.write_text('lc2:$DFFF-$E000 "lc.s" 3\naux0lc1:$F000 "lc.s" 5\n')
            a = Adapter()
            a.call = Mock()
            a.start('attach', dict(symbols=str(symbols)))
            self.assertEqual(a.position(dict(pc=0xDFFF, pc_bank='lc2'))[1], 3)
            self.assertEqual(a.position(dict(pc=0xE000, pc_bank='lc0'))[1], 3)
            self.assertEqual(a.position(dict(pc=0xF000, pc_bank='aux0lc0'))[1], 5)

    def test_source_stack_and_pagination(self):
        a = Adapter()
        a.bank = '*'
        a.by_pc = {('main', 2048): ('main.s', 6), ('aux0', 2048): ('aux.s', 4),
                   ('main', 2050): ('main.s', 7)}
        a.call = Mock(return_value=dict(frames=[
            dict(pc=2050, pc_bank='main', slot=0),
            dict(pc=2048, pc_bank='aux0', slot=248),
            dict(pc=4096, pc_bank='main', slot=250),  # executed in unmapped code
            dict(pc=2048, pc_bank='main', slot=253)]))
        result = a.handle('stackTrace', {})
        self.assertEqual(result['totalFrames'], 4)
        frames = result['stackFrames']
        self.assertEqual([frame['line'] for frame in frames], [7, 4, 0, 6])
        self.assertEqual(frames[1]['name'], 'JSR aux0:$0800')
        self.assertNotIn('source', frames[2])
        self.assertEqual(frames[1]['source']['name'], 'aux.s')
        page = a.handle('stackTrace', dict(startFrame=1, levels=1))
        self.assertEqual(page, dict(stackFrames=[frames[1]], totalFrames=4))
        self.assertFalse(a.handle('scopes', dict(frameId=2))['scopes'])
        self.assertTrue(a.handle('scopes', dict(frameId=1))['scopes'])

    def test_step_over_stays_on_source_line(self):
        a = Adapter()
        a.bank = '*'
        a.by_pc = {('*', 10): ('a.s', 1), ('*', 13): ('a.s', 1), ('*', 15): ('a.s', 2)}
        a.call = Mock(side_effect=[dict(pc=10), dict(pc=13, debug_hit=True, break_hit=False),
                                   dict(pc=15, break_hit=False)])
        a.handle('next', {})
        self.assertEqual(a.call.call_count, 3)
        a.call = Mock(side_effect=[dict(pc=10), dict(pc=13, break_hit=True)])
        a.event = Mock()
        a.handle('next', {})
        a.after()
        self.assertEqual(a.event.call_args.kwargs['reason'], 'breakpoint')

    def test_cc65(self):
        with tempfile.TemporaryDirectory() as tmp:
            symbols = Path(tmp) / 'program.dbg'
            symbols.write_text('file\tid=0,name="a file.s"\nseg\tid=0,start=0x800\n'
                               'span\tid=2,seg=0,start=2,size=3\nline\tid=1,file=0,line=9,span=2\n')
            a = Adapter()
            a.call = Mock()
            a.start('launch', dict(symbols=str(symbols), program='example.bin', address=2048))
            self.assertEqual(a.position(dict(pc=2052, pc_bank='main'))[1], 9)
            self.assertIsNone(a.position(dict(pc=2053)))
            self.assertTrue(a.call.call_args_list[0].kwargs['stopped'])
            a.call.assert_called_with('/debug/track_stack', enabled=True)

    def mapped(self, data):
        with tempfile.TemporaryDirectory() as tmp:
            symbols = Path(tmp).resolve() / 'program.dbg'
            symbols.write_bytes(data)
            a = Adapter()
            a.call = Mock()
            a.start('launch', dict(symbols=str(symbols), program='p.bin', address=2048))
            return a, symbols.parent

    def test_cc65_line_ranks(self):
        # A macro call (type 0) whose bytes a macro body (type 2) and a macro
        # parameter (type 3) name too, later in the file: the call owns them.
        # A C line (type 1) beats all; between equals the narrower span.
        a, _ = self.mapped(
            b'file\tid=0,name="m.s"\nseg\tid=0,start=0x800\n'
            b'span\tid=0,seg=0,start=0,size=3\nspan\tid=1,seg=0,start=1,size=1\n'
            b'span\tid=2,seg=0,start=8,size=2\n'
            b'line\tid=0,file=0,line=20,span=1\nline\tid=1,file=0,line=10,span=0\n'
            b'line\tid=2,file=0,line=3,type=2,count=1,span=0\n'
            b'line\tid=3,file=0,line=4,type=3,span=0+1\n'
            b'line\tid=4,file=0,line=30,type=1,span=2\nline\tid=5,file=0,line=31,span=2\n')
        at = [a.position(dict(pc=pc, pc_bank='main'))[1] for pc in (0x800, 0x801, 0x802, 0x808)]
        self.assertEqual(at, [10, 20, 10, 30])

    def test_cc65_names_are_raw(self):
        # ld65 escapes nothing, and a Windows tool may write the ANSI code page.
        for raw, name in ((b'src\\new.s', 'src\\new.s'), (b't\\main.s', 't\\main.s'),
                          (b'\xe9t\xe9.s', '\u00e9t\u00e9.s'),
                          ('\u00e9t\u00e9.s'.encode(), '\u00e9t\u00e9.s')):
            a, root = self.mapped(b'file\tid=0,name="' + raw + b'"\nseg\tid=0,start=0x800\n'
                                  b'span\tid=0,seg=0,start=0,size=1\nline\tid=0,file=0,line=1,span=0\n')
            self.assertEqual(a.position(dict(pc=2048, pc_bank='main'))[0], path_key(root / name))

    def test_launch_loads_into_the_configured_bank(self):
        # The launch's "bank" places the breakpoints; the program has to go
        # into the same bank's RAM (POST /program/load "bank"), or a program
        # meant for aux0 lands in main and no breakpoint is ever reached.
        with tempfile.TemporaryDirectory() as tmp:
            symbols = Path(tmp) / 'program.p2map'
            symbols.write_text(':$0800-$0801 "a.s" 4\n')
            for bank, sent in (('aux0', 'aux0'), ('*', None)):
                a = Adapter()
                a.call = Mock()
                a.start('launch', dict(symbols=str(symbols), program='p.bin', address=2048, bank=bank))
                route, = a.call.call_args_list[0].args
                self.assertEqual(route, '/program/load')
                self.assertEqual(a.call.call_args_list[0].kwargs.get('bank'), sent)
                self.assertEqual(a.position(dict(pc=2048, pc_bank='aux0'))[1] if sent else 4, 4)


if __name__ == '__main__':
    unittest.main()
