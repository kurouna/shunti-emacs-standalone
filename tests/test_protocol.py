"""Protocol tests for shunti_emacs_helper.exe (run: py -I tests\\test_protocol.py [path-to-exe]).

They check what mozc.el and elecxzy rely on: the shape of every reply, Mozc's consumed semantics, the
mode keys, conversion / paging / commit, undo and reconversion, and that learning survives a restart.
Each test uses a fresh temp profile and --keep=16 (the Composer otherwise times the first conversion to
decide how much input to keep unfrozen).
"""
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from helper import Helper, candidates, default_exe, parse, preedit_text, result  # noqa: E402

EXE = default_exe()


def code_points(s):
    return len(s)  # Python str counts code points


class Base(unittest.TestCase):
    def setUp(self):
        self.h = Helper(EXE)
        self.h.create()

    def tearDown(self):
        self.h.close()
        shutil.rmtree(self.h.profile, ignore_errors=True)

    def assertWellFormed(self, out):
        self.assertIn(out.get('mode'), ('hiragana', 'direct'))
        self.assertIn(out.get('consumed'), (True, False))
        p = out.get('preedit')
        if p:
            self.assertTrue(out['consumed'], 'a preedit only comes with a consumed key')
            text = ''.join(s['value'] for s in p['segment'])
            self.assertGreater(len(text), 0)
            self.assertTrue(0 <= p['cursor'] <= code_points(text), p)
            for s in p['segment']:
                self.assertIn(s['annotation'], ('underline', 'highlight'))
                self.assertEqual(s['value-length'], code_points(s['value']))
        w = out.get('candidate-window')
        if w:
            self.assertTrue(p, 'a candidate window only comes with a preedit')
            self.assertGreater(len(w['candidate']), 0)
            self.assertLessEqual(len(w['candidate']), w['page-size'])
            self.assertIn(w['category'], ('conversion', 'suggestion'))
            idx = [c['index'] for c in w['candidate']]
            self.assertEqual(idx, list(range(idx[0], idx[0] + len(idx))))
            if 'focused-index' in w:
                self.assertIn(w['focused-index'], idx)
                self.assertLess(w['focused-index'], w['size'])
        r = out.get('result')
        if r:
            self.assertEqual(r['type'], 'string')
            self.assertGreater(len(r['value']), 0)


class GreetingTest(unittest.TestCase):
    def test_greeting(self):
        h = Helper(EXE)
        try:
            g = h.greeting
            self.assertIs(g['mozc-emacs-helper'], True)
            self.assertEqual(g['config']['preedit-method'], 'roman')
            self.assertEqual(g['send-command'], ['convert-reverse', 'undo', 'set-context'])
            self.assertEqual(g['settings'], SETTINGS_KEYS)
            self.assertEqual(g['engine'], 'shunti')
            self.assertTrue(g['model'])
            # CI builds with -Version and checks the greeting says it (the tag without the v)
            if os.environ.get('SHUNTI_EXPECT_VERSION'):
                self.assertEqual(g['version'], os.environ['SHUNTI_EXPECT_VERSION'])
        finally:
            h.close()

    def test_bad_lines_exit_with_an_error(self):
        for line, error in [('', 'scan-error'), ('(1 Foo)', 'void-function'), ('(1 SendKey 1 300)', 'wrong-type-argument'),
                            ('(1 CreateSession 2)', 'wrong-number-of-arguments'), ('(1 SendCommand 1 nope)', 'void-function')]:
            h = Helper(EXE)
            try:
                out = h.raw(line)
                self.assertEqual(out['error'], error, line)
                self.assertEqual(h.proc.wait(timeout=10), 1)
            finally:
                h.close()

    def test_a_folder_named_like_a_model_is_not_taken_for_one(self):
        # The model is the one shuntelligence-open-*.bin file next to the exe; a folder of that name is skipped.
        src = os.path.dirname(os.path.abspath(EXE))
        d = tempfile.mkdtemp(prefix='shunti-model-')
        try:
            for name in os.listdir(src):
                if name.endswith('.exe') or name.endswith('.bin') or name.endswith('.tsv'):
                    dst = name.replace('shuntelligence-open-S9', 'shuntelligence-open-T1')
                    try:
                        os.link(os.path.join(src, name), os.path.join(d, dst))  # no 75 MB copy
                    except OSError:
                        shutil.copy(os.path.join(src, name), os.path.join(d, dst))
            os.mkdir(os.path.join(d, 'shuntelligence-open-A0.bin'))  # sorts before the real one
            h = Helper(os.path.join(d, os.path.basename(EXE)))
            try:
                self.assertEqual(h.greeting['model'], 'T1')
            finally:
                h.close()
                shutil.rmtree(h.profile, ignore_errors=True)
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_relative_profile_is_refused(self):
        p = subprocess.run([EXE, '--profile_dir=relative\\dir'], input=b'', capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 1)
        self.assertEqual(parse(p.stdout.decode('utf-8'))['error'], 'file-error')


class ComposeTest(Base):
    def test_typing_shows_suggestions(self):
        out = self.h.type('kisya')
        self.assertWellFormed(out)
        self.assertEqual(preedit_text(out), 'きしゃ')
        self.assertTrue(all(s['annotation'] == 'underline' for s in out['preedit']['segment']))
        w = out['candidate-window']
        self.assertEqual(w['category'], 'suggestion')
        self.assertNotIn('focused-index', w)
        self.assertTrue(all('shortcut' not in c.get('annotation', {}) for c in w['candidate']))
        self.assertIn('記者', candidates(out))

    def test_conversion_segments_keys_and_candidates(self):
        self.h.type('kisyanokisyagakisyadekisyasita')
        out = self.h.key('space')
        self.assertWellFormed(out)
        segs = out['preedit']['segment']
        self.assertEqual(''.join(s['value'] for s in segs), '貴社の記者が汽車で帰社した')
        self.assertEqual(''.join(s['key'] for s in segs), 'きしゃのきしゃがきしゃできしゃした')
        self.assertEqual([s['annotation'] for s in segs][0], 'highlight')
        self.assertEqual(out['preedit']['highlighted-position'], 0)
        w = out['candidate-window']
        self.assertEqual(w['category'], 'conversion')
        self.assertEqual(w['focused-index'], 0)
        self.assertEqual([c['annotation']['shortcut'] for c in w['candidate']], [str(i + 1) for i in range(len(w['candidate']))])
        self.assertEqual(out['all-candidate-words']['candidates'][0]['value'], segs[0]['value'])

        out = self.h.key('right')
        self.assertWellFormed(out)
        segs = out['preedit']['segment']
        self.assertEqual([s['annotation'] for s in segs], ['underline', 'highlight', 'underline', 'underline'])
        self.assertEqual(out['preedit']['highlighted-position'], code_points(segs[0]['value']))
        self.assertEqual(candidates(out)[0], segs[1]['value'])

    def test_paging_and_digits(self):
        self.h.type('kanji')
        out = self.h.key('space')
        size = out['candidate-window']['size']
        self.assertGreater(size, 9)
        out = self.h.key('pagedown')
        self.assertWellFormed(out)
        self.assertEqual(out['candidate-window']['focused-index'], 9)
        self.assertEqual(out['candidate-window']['candidate'][0]['index'], 9)
        out = self.h.key(ord('3'))
        self.assertWellFormed(out)
        self.assertEqual(out['candidate-window']['focused-index'], 11)
        chosen = out['candidate-window']['candidate'][2]['value']
        self.assertEqual(preedit_text(out), chosen)
        out = self.h.key('enter')
        self.assertWellFormed(out)
        self.assertEqual(result(out), chosen)
        self.assertNotIn('preedit', out)

    def test_cancel_with_escape_and_ctrl_g(self):
        for cancel in (('escape',), (ord('g'), 'ctrl')):
            self.h.type('kanji')
            self.h.key('space')
            out = self.h.key(*cancel)
            self.assertEqual(preedit_text(out), 'かんじ')
            out = self.h.key(*cancel)
            self.assertWellFormed(out)
            self.assertIsNone(preedit_text(out))
            self.assertIsNone(result(out))
            self.assertTrue(out['consumed'])

    def test_keys_while_composing_are_consumed(self):
        self.h.type('kanji')
        for keys in ((ord('x'), 'ctrl'), (ord('x'), 'alt'), ('f1',), ('insert',), ('undefined-key-name',)):
            out = self.h.key(*keys)
            self.assertWellFormed(out)
            self.assertTrue(out['consumed'], keys)
            self.assertEqual(preedit_text(out), 'かんじ', keys)
        out = self.h.key(ord('h'), 'ctrl')
        self.assertEqual(preedit_text(out), 'かん')

    def test_idle_keys_go_back(self):
        for keys in (('enter',), ('left',), ('backspace',), ('tab',), (ord('a'), 'ctrl'), (ord('x'), 'alt'), ('escape',)):
            out = self.h.key(*keys)
            self.assertWellFormed(out)
            self.assertFalse(out['consumed'], keys)
        out = self.h.key('space')
        self.assertEqual(result(out), '　')
        out = self.h.key('space', 'shift')
        self.assertEqual(result(out), ' ')

    def test_shift_enter_commits_what_is_shown(self):
        out = self.h.type('tesuto')
        shown = preedit_text(out)
        out = self.h.key('enter', 'shift')
        self.assertEqual(result(out), shown)

    def test_modes(self):
        out = self.h.type('kanji')
        out = self.h.key('off')
        self.assertEqual(out['mode'], 'direct')
        self.assertEqual(result(out), 'かんじ')
        self.assertNotIn('preedit', out)
        out = self.h.key(ord('a'))
        self.assertEqual((out['mode'], out['consumed']), ('direct', False))
        out = self.h.key('on')
        self.assertEqual(out['mode'], 'hiragana')
        out = self.h.key('hankaku')
        self.assertEqual(out['mode'], 'direct')
        out = self.h.key('kanji')
        self.assertEqual(out['mode'], 'hiragana')
        out = self.h.key('off')
        out = self.h.key('kana')
        self.assertEqual(out['mode'], 'hiragana')

    def test_eisu_toggles_like_hankaku(self):
        # elecxzy sends the JIS 英数 key as eisu.  Mozc toggles hiragana / half-width alphanumeric with it; this
        # helper has no alphanumeric mode, so it toggles hiragana / direct (ASCII), committing what is shown.
        out = self.h.key('eisu')
        self.assertEqual((out['mode'], out['consumed']), ('direct', True))
        out = self.h.key('eisu')
        self.assertEqual((out['mode'], out['consumed']), ('hiragana', True))
        self.h.type('ka')
        out = self.h.key('eisu')
        self.assertEqual((out['mode'], result(out)), ('direct', 'か'))
        self.assertNotIn('preedit', out)

    def test_unknown_session_id_starts_a_session(self):
        out = self.h.request('SendKey 42 97')
        self.assertEqual(out['emacs-session-id'], 42)
        self.assertEqual(preedit_text(out['output']), 'あ')

    def test_cursor_counts_code_points(self):
        self.h.type('kisya')
        out = self.h.key('space')
        all_words = [c['value'] for c in out['all-candidate-words']['candidates']]
        emoji = [w for w in all_words if any(ord(ch) > 0xFFFF for ch in w)]
        self.assertTrue(emoji, all_words)
        for _ in range(all_words.index(emoji[0])):
            out = self.h.key('down')
        self.assertWellFormed(out)
        self.assertEqual(preedit_text(out), emoji[0])
        self.assertEqual(out['preedit']['cursor'], code_points(emoji[0]))


class UndoReconvertTest(Base):
    def test_undo_brings_the_commit_back_and_cancel_drops_it(self):
        self.h.type('kanji')
        self.h.key('space')
        committed = result(self.h.key('enter'))
        out = self.h.command('undo')
        self.assertWellFormed(out)
        self.assertEqual(out['deletion-range'], {'offset': -code_points(committed), 'length': code_points(committed)})
        self.assertEqual(preedit_text(out), committed)
        self.assertEqual(out['candidate-window']['category'], 'conversion')
        out = self.h.key('escape')
        self.assertIsNone(preedit_text(out))
        self.assertIsNone(result(out), 'Mozc drops the text of an undo on cancel')

    def test_undo_only_right_after_a_commit(self):
        out = self.h.command('undo')
        self.assertNotIn('deletion-range', out)
        self.assertNotIn('preedit', out)
        for forget in (('left',), (ord('a'), 'ctrl'), ('off',)):
            self.h.key('on')
            self.h.type('kanji')
            self.h.key('space')
            self.h.key('enter')
            out = self.h.key(*forget)  # a key passed back to Emacs (or a mode change) ends the undo window
            self.assertFalse(out['consumed'] and forget != ('off',), forget)
            self.h.key('on')
            out = self.h.command('undo')
            self.assertNotIn('deletion-range', out, forget)

    def test_reconvert_recent_commit_and_cancel_restores(self):
        self.h.type('isyaniiku')
        self.h.key('space')
        text = result(self.h.key('enter'))
        out = self.h.command('convert-reverse', text)
        self.assertWellFormed(out)
        self.assertEqual(preedit_text(out), text)
        self.assertIn('candidate-window', out)
        self.assertIn('all-candidate-words', out)
        out = self.h.key('escape')
        self.assertIsNone(preedit_text(out))
        self.assertEqual(result(out), text)

    def test_reconvert_kana_and_unknown(self):
        out = self.h.command('convert-reverse', 'かんじ')
        self.assertEqual(preedit_text(out) is not None, True)
        self.h.key('escape')
        self.h.key('escape')
        out = self.h.command('convert-reverse', '知らない漢字の文')
        self.assertTrue(out['consumed'])
        self.assertNotIn('preedit', out)

    def test_set_context_is_accepted(self):
        out = self.h.command('set-context', '病院の')
        self.assertEqual(out, {})
        self.h.type('isyaniiku')
        out = self.h.key('space')
        self.assertEqual(preedit_text(out), '医者に行く')

    def test_a_long_context_keeps_its_end(self):
        # Front ends send at most 256 code points; a longer one is cut to its last 256, as in mozc-emacs-standalone.
        # The cut falls inside a run of surrogate pairs, which must stay whole.
        self.assertEqual(self.h.command('set-context', 'あ' * 5000 + '😀' * 300 + '病院の'), {})
        self.h.type('isyaniiku')
        self.assertEqual(preedit_text(self.h.key('space')), '医者に行く')

    def convert_kisya(self, before=()):
        """Runs the given requests, types きしゃ, converts it, cancels and returns the conversion."""
        for b in before:
            b()
        self.h.type('kisya')
        text = preedit_text(self.h.key('space'))
        for _ in range(3):
            if not self.h.key('escape').get('preedit'):
                break
        return text

    def test_context_applies_to_the_next_key_only(self):
        train = lambda: self.h.command('set-context', '蒸気機関車の')  # noqa: E731
        plain = self.convert_kisya()
        # Right before the key that starts the composition, the context changes the conversion
        self.assertNotEqual(plain, self.convert_kisya([train]))
        # A key that starts no composition, or another command, takes the context away
        for between in (lambda: self.h.key('left'), lambda: self.h.key('escape'), lambda: self.h.command('undo')):
            self.assertEqual(plain, self.convert_kisya([train, between]))

# The keys of <profile_dir>settings.json the helper reads, in the greeting's order.
SETTINGS_KEYS = ['space_fullwidth', 'punct', 'digits_fullwidth', 'numpad', 'half_symbols', 'live',
                 'live_display', 'live_commit', 'punct_commit', 'caps_alpha', 'latin_auto', 'typo_fix',
                 'typo_level', 'page_size']


class SettingsTest(Base):
    """<profile_dir>settings.json: read before a key whenever nothing is composing, no restart needed."""

    def path(self):
        return os.path.join(self.h.profile, 'settings.json')

    def write(self, value, raw=None):
        """Replaces the file as elecxzy does (a temp file renamed over it)."""
        tmp = self.path() + '.tmp'
        with open(tmp, 'wb') as f:
            f.write(raw if raw is not None else json.dumps(value).encode('utf-8'))
        os.replace(tmp, self.path())

    def idle_space(self, *mods):
        return result(self.h.key('space', *mods))

    def typed(self, text):
        """The preedit after typing text, then cancelled."""
        shown = preedit_text(self.h.type(text))
        for _ in range(3):
            if not self.h.key('escape').get('preedit'):
                break
        return shown

    def test_space_width_follows_the_file_without_a_restart(self):
        self.assertEqual(self.idle_space(), '　')  # no file: the engine's defaults
        self.write({'space_fullwidth': False})
        self.assertEqual(self.idle_space(), ' ')
        self.assertEqual(self.idle_space('shift'), '　')  # Shift still gives the other width
        self.write({'space_fullwidth': True})
        self.assertEqual(self.idle_space(), '　')

    def test_deleting_the_file_restores_the_defaults(self):
        self.write({'space_fullwidth': False})
        self.assertEqual(self.idle_space(), ' ')
        os.remove(self.path())
        self.assertEqual(self.idle_space(), '　')

    def test_a_change_waits_until_nothing_is_composing(self):
        self.h.type('ka')
        self.write({'punct': 1})
        self.assertEqual(preedit_text(self.h.type(',')), 'か、')  # the composition keeps what it started with
        self.h.key('enter')
        self.assertEqual(self.typed('ka,'), 'か，')

    def test_a_broken_file_keeps_the_last_values_and_is_left_alone(self):
        self.write({'space_fullwidth': False})
        self.assertEqual(self.idle_space(), ' ')
        self.write(None, raw=b'{"space_fullwidth": tr')
        self.assertEqual(self.idle_space(), ' ')
        self.assertFalse([f for f in os.listdir(self.h.profile) if 'broken' in f])
        with open(self.path(), 'rb') as f:
            self.assertEqual(f.read(), b'{"space_fullwidth": tr')
        self.write(None, raw=b'[1, 2]')  # JSON, but not an object
        self.assertEqual(self.idle_space(), ' ')

    def test_wrong_types_and_unknown_keys_are_ignored(self):
        self.write({'space_fullwidth': 'no', 'theme': 'dark', 'private_mode': True, 'punct': 1e300})
        self.assertEqual(self.idle_space(), '　')
        self.assertEqual(self.typed('ka,'), 'か、')  # a number out of range is clamped, never undefined
        self.write({'punct': 3})
        self.assertEqual(self.typed('ka,.'), 'か，。')

    def test_an_empty_file_means_the_defaults(self):
        # elecxzy reads an empty (or blank) settings.json as {} and shows the defaults, so the helper does too.
        for raw in (b'', b' \r\n', b'\xef\xbb\xbf'):
            self.write({'space_fullwidth': False})
            self.assertEqual(self.idle_space(), ' ')
            self.write(None, raw=raw)
            self.assertEqual(self.idle_space(), '　', raw)

    def test_a_replacement_with_the_same_size_and_time_is_seen(self):
        # File times move in clock ticks (about 15.6 ms), so two writes in one tick can leave the time and the
        # size as they were.  A rename puts another file there, which the helper must still notice.
        self.write({'punct': 1})
        self.assertEqual(self.typed('ka,'), 'か，')
        before = os.stat(self.path())
        self.write({'punct': 2})
        os.utime(self.path(), ns=(before.st_atime_ns, before.st_mtime_ns))
        after = os.stat(self.path())
        self.assertEqual((after.st_size, after.st_mtime_ns), (before.st_size, before.st_mtime_ns))
        self.assertEqual(self.typed('ka,.'), 'か、．')

    def test_a_file_it_cannot_look_at_keeps_the_last_values(self):
        # Only a missing file means the defaults.  Any other failure (a scanner, a writer holding the file) is
        # tried again before the next key.
        self.write({'space_fullwidth': False})
        self.assertEqual(self.idle_space(), ' ')
        user = os.environ['USERNAME']
        deny = [['icacls', self.path(), '/deny', f'{user}:(RA)'], ['icacls', self.h.profile, '/deny', f'{user}:(RD)']]
        try:
            for c in deny:
                subprocess.run(c, check=True, capture_output=True)
            self.assertFalse(os.path.exists(self.path()))  # Python cannot look at it either
            self.assertEqual(self.idle_space(), ' ')
        finally:
            for c in reversed(deny):
                subprocess.run(['icacls', c[1], '/remove:d', user], check=True, capture_output=True)
        self.assertEqual(self.idle_space(), ' ')
        os.remove(self.path())
        self.assertEqual(self.idle_space(), '　')

    def test_a_bom_is_accepted(self):
        self.write(None, raw=b'\xef\xbb\xbf{"space_fullwidth": false}')
        self.assertEqual(self.idle_space(), ' ')

    def test_digits_and_half_symbols(self):
        self.write({'digits_fullwidth': True, 'half_symbols': '!'})
        self.assertEqual(self.typed('1!?'), '１!？')

    def test_page_size(self):
        self.write({'page_size': 5})
        self.h.type('kanji')
        w = self.h.key('space')['candidate-window']
        self.assertEqual(w['page-size'], 5)
        self.assertLessEqual(len(w['candidate']), 5)
        self.h.key('escape')
        self.h.key('escape')
        self.write({'page_size': 1})  # clamped to 5..9, as the engine does
        self.h.type('kanji')
        self.assertEqual(self.h.key('space')['candidate-window']['page-size'], 5)

    def test_live_display_converts_while_typing(self):
        self.write({'live_display': True})
        shown = self.typed('kanji')
        self.assertNotEqual(shown, 'かんじ')

    def test_a_new_session_reads_the_file(self):
        self.h.request(f'DeleteSession {self.h.sid}')
        self.write({'space_fullwidth': False})
        self.h.create()
        self.assertEqual(self.idle_space(), ' ')


class LearningTest(unittest.TestCase):
    def test_a_picked_candidate_survives_a_restart(self):
        profile = tempfile.mkdtemp(prefix='shunti-test-')
        try:
            h = Helper(EXE, profile=profile)
            h.create()
            h.type('kanji')
            out = h.key('space')
            cands = out['candidate-window']['candidate']
            target = [c['value'] for c in cands if c['value'] != cands[0]['value'] and c['value'] != 'かんじ'][0]
            while preedit_text(out) != target:
                out = h.key('down')
            self.assertEqual(result(h.key('enter')), target)
            h.proc.kill()  # mozc.el ends the helper with quit-process: nothing may wait for a clean exit
            h.close()
            h = Helper(EXE, profile=profile)
            h.create()
            h.type('kanji')
            out = h.key('space')
            self.assertEqual(preedit_text(out), target)
            h.close()
        finally:
            shutil.rmtree(profile, ignore_errors=True)


class MonkeyTest(Base):
    KEYS = [[ord(c)] for c in 'aiueokstnhmyrwgzdbp-,.'] + [
        ['space'], ['enter'], ['backspace'], ['escape'], ['left'], ['right'], ['up'], ['down'], ['tab'],
        ['pagedown'], ['pageup'], ['home'], ['end'], ['f7'], ['f8'], ['f10'], ['henkan'], ['muhenkan'],
        ['right', 'shift'], ['left', 'shift'], [ord('g'), 'ctrl'], [ord('h'), 'ctrl'], [ord('2')],
        ['delete', 'ctrl'], ['off'], ['on'], ['hankaku'], ['eisu'],
    ]

    def test_random_keys_keep_every_reply_well_formed(self):
        seed = int(os.environ.get('SHUNTI_SEED', random.randrange(1 << 30)))
        rnd = random.Random(seed)
        for i in range(600):
            keys = rnd.choice(self.KEYS)
            if rnd.random() < 0.02:
                out = self.h.command('undo')
            elif rnd.random() < 0.02:
                out = self.h.command('convert-reverse', rnd.choice(['かんじ', '漢字', 'テスト', '医者']))
            else:
                out = self.h.key(*keys)
            with self.subTest(seed=seed, step=i, keys=keys):
                self.assertWellFormed(out)


if __name__ == '__main__':
    if len(sys.argv) > 1 and os.path.exists(sys.argv[1]):
        EXE = os.path.abspath(sys.argv.pop(1))  # CreateProcess does not take a relative path with forward slashes
    unittest.main(verbosity=2)
