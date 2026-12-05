"""Drives shunti_emacs_helper.exe over its S-expression protocol (test harness).

Replies are parsed into Python values: an alist becomes a dict (a key that repeats keeps a list), a
list of alists a list, t / nil True / False, other symbols str, strings str.
"""
import os
import subprocess
import tempfile


class Sym(str):
    pass


def _tokens(text):
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c.isspace():
            i += 1
        elif c in '()':
            yield c
            i += 1
        elif c == '"':
            j, buf = i + 1, []
            while text[j] != '"':
                if text[j] == '\\':
                    j += 1
                buf.append(text[j])
                j += 1
            yield ('str', ''.join(buf))
            i = j + 1
        elif c == '.' and (i + 1 == n or text[i + 1].isspace()):
            yield '.'
            i += 1
        else:
            j = i
            while j < n and not text[j].isspace() and text[j] not in '()"':
                j += 1
            yield ('atom', text[i:j])
            i = j


def _read_list(tokens):
    items, dotted = [], None
    while True:
        t = next(tokens)
        if t == ')':
            return ('cons', items, dotted)
        if t == '.':
            dotted = _read(next(tokens), tokens)
            assert next(tokens) == ')'
            return ('cons', items, dotted)
        items.append(_read(t, tokens))


def _read(t, tokens):
    if t == '(':
        return _read_list(tokens)
    kind, v = t
    if kind == 'str':
        return v
    if v == 't':
        return True
    if v == 'nil':
        return False
    try:
        return int(v)
    except ValueError:
        return Sym(v)


def _is_entry(x):
    return (isinstance(x, tuple) and x[0] == 'pair') or (isinstance(x, list) and x and isinstance(x[0], Sym))


def _to_py(v):
    if not (isinstance(v, tuple) and v[0] == 'cons'):
        return v
    _, items, dotted = v
    if dotted is not None:
        assert len(items) == 1 and isinstance(items[0], Sym), v
        return ('pair', str(items[0]), _to_py(dotted))
    vals = [_to_py(x) for x in items]
    if not vals:
        return {}
    if all(_is_entry(x) for x in vals) and any(isinstance(x, tuple) or any(isinstance(y, dict) for y in x[1:]) for x in vals):
        d = {}
        for x in vals:
            if isinstance(x, tuple):
                d[x[1]] = x[2]
            else:
                d[str(x[0])] = x[1:]
        return d
    return vals


def parse(text):
    tokens = _tokens(text)
    return _to_py(_read(next(tokens), tokens))


class Helper:
    def __init__(self, exe, profile=None, keep=16, extra=()):
        self.profile = profile or tempfile.mkdtemp(prefix='shunti-test-')
        args = [exe, '--suppress_stderr', f'--profile_dir={self.profile}']
        if keep:
            args.append(f'--keep={keep}')
        args += list(extra)
        self.proc = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.greeting = parse(self._read())
        self.event = 0
        self.sid = None

    def _read(self):
        line = self.proc.stdout.readline()
        if not line:
            raise RuntimeError('helper exited')
        return line.decode('utf-8')

    def raw(self, line):
        self.proc.stdin.write(line.encode('utf-8') + b'\n')
        self.proc.stdin.flush()
        return parse(self._read())

    def request(self, body):
        self.event += 1
        reply = self.raw(f'({self.event} {body})')
        assert reply['emacs-event-id'] == self.event, reply
        return reply

    def create(self):
        r = self.request('CreateSession')
        self.sid = r['emacs-session-id']
        return r

    def key(self, *keys):
        """keys: a str of printable ASCII is sent one char per request; a list sends one key + modifiers."""
        return self.request(f'SendKey {self.sid} ' + ' '.join(str(k) for k in keys))['output']

    def type(self, text):
        out = None
        for ch in text:
            out = self.key(ord(ch)) if ch != ' ' else self.key('space')
        return out

    def command(self, name, text=None):
        arg = '' if text is None else ' "' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'
        return self.request(f'SendCommand {self.sid} {name}{arg}')['output']

    def close(self):
        try:
            self.proc.stdin.close()
            self.proc.wait(timeout=10)
        except Exception:
            self.proc.kill()
            self.proc.wait(timeout=10)
        self.proc.stdout.close()


def preedit_text(out):
    p = out.get('preedit')
    if not p:
        return None
    return ''.join(s['value'] for s in p['segment'])


def candidates(out):
    w = out.get('candidate-window')
    return [c['value'] for c in w['candidate']] if w else []


def result(out):
    r = out.get('result')
    return r['value'] if r else None


def default_exe():
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.join(here, '..', 'dist', 'shunti_emacs_helper.exe')
