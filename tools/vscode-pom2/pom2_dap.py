#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""POM2 Debug Adapter Protocol bridge. Stdio belongs exclusively to DAP."""
import base64
import http.client
import json
import os
from pathlib import Path
import queue
import re
import sys
import threading
from urllib.parse import urlsplit


def path_key(path):
    return os.path.normcase(str(Path(path).resolve()))


def cc65(text):
    files, segments, spans, lines = {}, {}, {}, []
    for row in text.splitlines():
        fields = row.split(None, 1)
        if len(fields) != 2 or fields[0] not in ('file', 'seg', 'span', 'line'):
            continue
        kind, data = fields
        # ld65 writes a name as it is, with no escaping: a Windows path keeps
        # its backslashes ([B] cc65 src/ld65/fileinfo.c, PrintDbgFileInfo).
        attrs = dict(re.findall(r'(\w+)=("[^"]*"|[^,]+)', data))
        index = attrs['id']
        if kind == 'file':
            files[index] = attrs['name'][1:-1]
        elif kind == 'seg':
            segments[index] = int(attrs['start'], 0)
        elif kind == 'span':
            spans[index] = attrs['seg'], int(attrs['start'], 0), int(attrs['size'], 0)
        elif 'span' in attrs:
            lines.append(attrs)
    # The rules of POM2's own converter (Cc65DebugInfo.h): a C line over an
    # assembler line over a macro body line, the narrower span between equals,
    # macro parameters (type 3) never. The last row written to a byte wins.
    ranks = {'2': 0, '0': 1, '1': 2}
    rows = []
    for row in lines:
        rank = ranks.get(row.get('type', '0'))
        if rank is None:
            continue
        for index in set(row['span'].split('+')):
            if index not in spans:
                continue
            seg, offset, size = spans[index]
            start = segments[seg] + offset
            if size > 0 and start + size <= 65536:
                rows.append((rank, -size, start, files[row['file']], int(row['line'])))
    for _, size, start, name, line in sorted(rows, key=lambda r: r[:2]):
        yield '', start, start - size - 1, name, line


def read_symbols(path):
    # The tools write paths as the OS gave them: UTF-8, or on Windows the
    # ANSI code page. The C++ side does the same (utf8OrWindows1252).
    data = path.read_bytes()
    try:
        return data.decode('utf-8-sig')
    except UnicodeDecodeError:
        return data.decode('cp1252', errors='replace')


def cell_bank(bank, pc):
    # A language card bank named at $E000-$FFFF is the card's shared 8 KB:
    # POM2 reports that cell as lc0 (aux<N>lc0) whichever $D000 bank is in.
    if pc >= 0xE000 and re.fullmatch(r'(aux\d+)?lc[12]', bank):
        return bank[:-1] + '0'
    return bank


def p2map(text):
    for row in text.splitlines():
        if not row.strip() or row.lstrip().startswith('#'):
            continue
        span, source = row.split(None, 1)
        name, line = source.rsplit(None, 1)
        bank, _, span = span.rpartition(':')
        first, _, last = span.partition('-')
        yield bank, int(first.lstrip('$'), 16), int((last or first).lstrip('$'), 16), (
            json.loads(name) if name.startswith('"') else name), int(line)


class Adapter:
    def __init__(self):
        self.seq = 0
        self.running = False
        self.by_pc = {}
        self.by_line = {}
        self.owned = {}
        self.requested = {}
        self.done = False
        self.tracking = False
        self.after = None

    def send(self, **packet):
        self.seq += 1
        data = json.dumps(dict(seq=self.seq, **packet)).encode()
        sys.stdout.buffer.write(f'Content-Length: {len(data)}\r\n\r\n'.encode() + data)
        sys.stdout.buffer.flush()

    def event(self, event, **body):
        self.send(type='event', event=event, body=body)

    def call(self, route, **body):
        conn = http.client.HTTPConnection('127.0.0.1', self.port, timeout=6)
        try:
            headers = {'Content-Type': 'application/json', 'X-POM2-Token': os.getenv('POM2_TOKEN', '')}
            post = route != '/debug/stack' and route.startswith(('/debug/', '/program/'))
            conn.request('POST' if post else 'GET', route, json.dumps(body) if post else None, headers)
            reply = conn.getresponse()
            result = json.loads(reply.read())
            if reply.status != 200 or not result.get('ok'):
                raise ValueError(result.get('error', f'{route} returned {reply.status}'))
            return result
        finally:
            conn.close()

    def start(self, command, args):
        endpoint = urlsplit(args.get('endpoint', 'http://127.0.0.1:6503'))
        if endpoint.scheme != 'http' or endpoint.hostname not in ('localhost', '127.0.0.1'):
            raise ValueError('Expected a local POM2 HTTP endpoint')
        self.port = endpoint.port or 80
        self.bank = args.get('bank', '*')
        self.entry = args.get('stopOnEntry', command == 'attach')
        symbols = Path(args['symbols']).resolve()
        root = Path(args.get('sourceRoot', symbols.parent))
        text = read_symbols(symbols)
        total = 0
        rows = cc65(text) if symbols.suffix.lower() == '.dbg' else p2map(text)
        for bank, lo, hi, name, line in rows:
            total += hi - lo + 1
            if not 0 <= lo <= hi <= 65535 or line < 1 or total > 2**20:
                raise ValueError('Invalid or excessively overlapping source ranges')
            source = path_key(root / name)
            for pc in range(lo, hi + 1):
                self.by_pc[cell_bank(bank or self.bank, pc), pc] = source, line
        for key, location in sorted(self.by_pc.items()):
            self.by_line.setdefault(location, {}).setdefault(key[0], key[1])
        if not self.by_pc:
            raise ValueError('No source spans. Assemble with -g and link with --dbgfile.')
        if command == 'launch':
            addr = args['address']
            # The program goes into the bank the breakpoints are set in; '*'
            # (any) is the CPU's current mapping, the route's default.
            where = {} if self.bank == '*' else dict(bank=self.bank)
            self.call('/program/load', path=str(Path(args['program']).resolve()), addr=addr,
                      run=args.get('entry', addr), stopped=True, **where)
        else:
            self.call('/debug/pause')
        self.call('/debug/track_stack', enabled=True)
        self.tracking = True
        self.after = lambda: self.event('initialized')

    def position(self, cpu):
        pc = cpu['pc']
        return self.by_pc.get((cpu.get('pc_bank', self.bank), pc), self.by_pc.get(('*', pc)))

    def breakpoints(self, args):
        path = path_key(args['source']['path'])
        wanted, answers = {}, []
        for b in args.get('breakpoints', []):
            key = self.by_line.get((path, b['line']))
            answers.append(dict(verified=bool(key), line=b['line']))
            if key:
                for bank, addr in key.items():
                    wanted[bank, addr] = b.get('condition', '')
            else:
                answers[-1]['message'] = 'No mapped code at this line'
        self.requested[path] = wanted
        goals = {k: v for group in self.requested.values() for k, v in group.items()}
        for bank, addr in self.owned.keys() - goals.keys():
            self.call('/debug/breakpoint', addr=addr, bank=bank, remove=True)
            del self.owned[bank, addr]
        for (bank, addr), condition in goals.items():
            if self.owned.get((bank, addr)) == condition:
                continue
            self.call('/debug/breakpoint', addr=addr, bank=bank, condition=condition, exclusive=(bank, addr) not in self.owned)
            self.owned[bank, addr] = condition
        return dict(breakpoints=answers)

    def stopped(self, reason):
        self.running = False
        self.after = lambda: self.event('stopped', reason=reason, threadId=1, allThreadsStopped=True)

    def handle(self, cmd, a):
        if cmd == 'initialize':
            return dict(supportsConfigurationDoneRequest=True, supportsReadMemoryRequest=True,
                        supportsConditionalBreakpoints=True, supportsSteppingGranularity=True,
                        supportsStepBack=True)
        if cmd in ('launch', 'attach'):
            self.start(cmd, a)
        elif cmd == 'setBreakpoints':
            return self.breakpoints(a)
        elif cmd == 'configurationDone' and self.entry:
            self.stopped('entry')
        elif cmd in ('configurationDone', 'continue'):
            self.call('/debug/continue', timeout_ms=0)
            self.running = True
            return dict(allThreadsContinued=True)
        elif cmd == 'threads':
            return dict(threads=[dict(id=1, name='Apple II CPU')])
        elif cmd == 'stackTrace':
            frames = []
            for cpu in self.call('/debug/stack')['frames']:
                pos = self.position(cpu)
                pc = cpu['pc']
                name = f"{cpu['pc_bank']}:${pc:04X}"
                if frames:
                    name = 'JSR ' + name
                frame = dict(id=len(frames)+1, name=name, line=0, column=0,
                             instructionPointerReference=hex(pc))
                if pos:
                    frame.update(source=dict(path=pos[0], name=Path(pos[0]).name), line=pos[1], column=1)
                frames.append(frame)
            start, count = a.get('startFrame', 0), a.get('levels', 0)
            if start < 0 or count < 0:
                raise ValueError('Invalid frame range')
            return dict(stackFrames=frames[start:start+count if count else None], totalFrames=len(frames))
        elif cmd == 'scopes':
            if a.get('frameId', 1) != 1:
                return dict(scopes=[])
            return dict(scopes=[dict(name='6502', presentationHint='registers', variablesReference=1,
                                     expensive=False)])
        elif cmd == 'variables':
            cpu = self.call('/cpu')
            values = [dict(name=k.upper(), value=f"${cpu[k]:0{4 if k == 'pc' else 2}X}",
                           variablesReference=0, memoryReference=hex(cpu[k])) for k in ('pc','a','x','y','sp','p')]
            values.append(dict(name='BANK', value=cpu.get('pc_bank', self.bank), variablesReference=0))
            return dict(variables=values)
        elif cmd == 'readMemory':
            addr = int(a['memoryReference'], 0) + a.get('offset', 0)
            count = min(a['count'], 4096, 65536-addr)
            if addr < 0 or count <= 0:
                raise ValueError('Outside CPU address space')
            data = self.call(f'/mem?addr={addr}&len={count}&bank=cpu')['data']
            return dict(address=hex(addr), data=base64.b64encode(bytes.fromhex(data)).decode(),
                        unreadableBytes=a['count']-count)
        elif cmd == 'pause':
            self.call('/debug/pause')
            self.stopped('pause')
        elif cmd in ('stepIn', 'next', 'stepBack', 'stepOut', 'reverseContinue'):
            op = dict(stepIn='step', next='step_over', stepBack='step_back', stepOut='step_out',
                      reverseContinue='run_back')[cmd]
            before = self.position(self.call('/cpu'))
            for _ in range(256):
                cpu = self.call('/debug/' + op)
                if (a.get('granularity') == 'instruction' or not before or self.position(cpu) != before
                        or cpu.get('break_hit') or cmd in ('stepOut','reverseContinue')):
                    break
            self.stopped('breakpoint' if cpu.get('break_hit') else 'step')
        elif cmd in ('disconnect', 'terminate'):
            self.done = True
            self.after = lambda: self.event('terminated')
        elif cmd not in ('setExceptionBreakpoints', 'setFunctionBreakpoints'):
            raise ValueError('Unsupported request: ' + cmd)
        return {}

    def run(self, messages):
        try:
            while not self.done:
                try:
                    req = messages.get(timeout=.05 if self.running else None)
                except queue.Empty:
                    try:
                        if self.call('/status')['mode'] == 'stopped':
                            self.running = False
                            self.event('stopped', reason='breakpoint', threadId=1, allThreadsStopped=True)
                    except Exception as exc:
                        self.event('output', category='stderr', output=str(exc)+'\n')
                        self.event('terminated')
                        break
                    continue
                if req is None:
                    break
                self.after = None
                response = dict(type='response', request_seq=req['seq'], command=req['command'])
                try:
                    body = self.handle(req['command'], req.get('arguments', {}))
                    self.send(**response, success=True, body=body)
                    if self.after:
                        self.after()
                except Exception as exc:
                    self.send(**response, success=False, message=str(exc))
        finally:
            if self.tracking:
                try:
                    self.call('/debug/track_stack', enabled=False)
                except (OSError, ValueError, http.client.HTTPException):
                    pass
            for bank, addr in self.owned:
                try:
                    self.call('/debug/breakpoint', addr=addr, bank=bank, remove=True)
                except Exception:
                    break


def read_packets(messages):
    # A poll failure can end the session while stdin is still open. Keep
    # sys.stdin's buffered lock out of the reader during CPython shutdown.
    stream = open(0, 'rb', closefd=False)
    try:
        while True:
            size = None
            while True:
                line = stream.readline()
                if not line:
                    return
                if line == b'\r\n':
                    break
                if line.lower().startswith(b'content-length:'):
                    size = int(line.split(b':')[1])
            if not size or not 0 < size <= 8*1024*1024:
                return
            packet = json.loads(stream.read(size))
            messages.put(packet)
            if packet.get('command') in ('disconnect', 'terminate'):
                return
    except (ValueError, OSError):
        return
    finally:
        messages.put(None)


if __name__ == '__main__':
    packets = queue.Queue()
    reader = threading.Thread(target=read_packets, args=(packets,), daemon=True)
    reader.start()
    adapter = Adapter()
    adapter.run(packets)
    if adapter.done:
        reader.join()
