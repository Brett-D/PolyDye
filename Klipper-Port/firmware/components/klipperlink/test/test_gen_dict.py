#!/usr/bin/env python3
# Tests for gen_dict.py (SPEC.md section 4 and scenario 7.2.31). Standard library only.
#
#   python3 test_gen_dict.py [--spec PATH]
#
# Scratch files go to build/gen_test next to this script.

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
GEN = os.path.join(ROOT, 'gen_dict.py')
INCLUDE = os.path.join(ROOT, 'include')
SCRATCH = os.path.join(HERE, 'build', 'gen_test')
SPEC = None   # set in main()

# Appendix A.
RESPONSE_IDS = [
    ('identify_response offset=%u data=%.*s', 0),
    ('config is_config=%c crc=%u is_shutdown=%c move_count=%hu', 2),
    ('clock clock=%u', 3),
    ('uptime high=%u clock=%u', 4),
    ('stats count=%u sum=%u sumsq=%u', 5),
    ('shutdown clock=%u static_string_id=%hu', 6),
    ('is_shutdown static_string_id=%hu', 7),
    ('starting', 8),
    ('polydye_status oid=%c flags=%c queued=%c passes=%u late_max=%u faults=%u store_count=%hu store_free=%u', 9),
    ('polydye_pass_info oid=%c layer=%hu pass=%hu present=%c columns=%hu cart=%c', 10),
    ('polydye_cartridge oid=%c template=%c pulse=%c', 11),
    ('polydye_level oid=%c line=%c state=%c remaining=%hu', 12),
    ('polydye_clock oid=%c stock=%c nominal_hz=%u measured_hz=%u', 13),
    ('polydye_run oid=%c fault_static_string_id=%hu columns=%u warm_left=%u underruns=%u overruns=%u late_max=%u '
     'fill_max=%u', 14),
    ('polydye_prewarm_state oid=%c state=%c start=%u end=%u columns=%u', 15),
    ('polydye_fire_gap oid=%c words=%c', 16),
    ('polydye_boot oid=%c reason=%c uptime_s=%u boots=%u prev_uptime_s=%u usb_detaches=%u port_closes=%u', 17),
]
COMMAND_IDS = [
    (1, True, 'kl_cmd_identify', 'identify offset=%u count=%c'),
    (18, False, 'kl_cmd_allocate_oids', 'allocate_oids count=%c'),
    (19, True, 'kl_cmd_get_config', 'get_config'),
    (20, False, 'kl_cmd_finalize_config', 'finalize_config crc=%u'),
    (21, True, 'kl_cmd_get_clock', 'get_clock'),
    (22, True, 'kl_cmd_get_uptime', 'get_uptime'),
    (23, True, 'kl_cmd_emergency_stop', 'emergency_stop'),
    (24, True, 'kl_cmd_clear_shutdown', 'clear_shutdown'),
    (25, True, 'kl_cmd_reset', 'reset'),
    (26, False, 'kl_cmd_config_polydye', 'config_polydye oid=%c'),
    (27, True, 'kl_cmd_polydye_query', 'polydye_query oid=%c'),
    (28, True, 'kl_cmd_polydye_query_pass', 'polydye_query_pass oid=%c layer=%hu pass=%hu'),
    (29, False, 'kl_cmd_polydye_set_mode', 'polydye_set_mode oid=%c boost=%c live=%c'),
    (30, False, 'kl_cmd_polydye_set_template', 'polydye_set_template oid=%c template=%c'),
    (31, False, 'kl_cmd_polydye_set_pulse', 'polydye_set_pulse oid=%c words=%c'),
    (32, True, 'kl_cmd_polydye_query_cartridge', 'polydye_query_cartridge oid=%c'),
    (33, False, 'kl_cmd_polydye_set_level', 'polydye_set_level oid=%c line=%c state=%c'),
    (34, True, 'kl_cmd_polydye_query_level', 'polydye_query_level oid=%c'),
    (35, False, 'kl_cmd_polydye_spit', 'polydye_spit oid=%c columns=%hu pattern=%c'),
    (36, False, 'kl_cmd_polydye_spit_run', 'polydye_spit_run oid=%c columns=%hu pattern=%c ext_words=%c '
                                           'period_us=%hu warm_columns=%hu warm_words=%c warm_period_us=%hu'),
    (37, False, 'kl_cmd_polydye_set_spit_random', 'polydye_set_spit_random oid=%c density=%hu repeat=%c colors=%c '
                                                  'first=%c last=%c per_pulse=%c'),
    (38, False, 'kl_cmd_polydye_set_clock', 'polydye_set_clock oid=%c stock=%c'),
    (39, True, 'kl_cmd_polydye_query_clock', 'polydye_query_clock oid=%c'),
    (40, False, 'kl_cmd_polydye_schedule', 'polydye_schedule oid=%c clock=%u period=%u frac=%hu layer=%hu pass=%hu'),
    (41, True, 'kl_cmd_polydye_cancel', 'polydye_cancel oid=%c'),
    (42, True, 'kl_cmd_polydye_query_run', 'polydye_query_run oid=%c'),
    (43, False, 'kl_cmd_polydye_prewarm', 'polydye_prewarm oid=%c clock=%u columns=%hu period_us=%hu'),
    (44, True, 'kl_cmd_polydye_query_prewarm', 'polydye_query_prewarm oid=%c'),
    (45, False, 'kl_cmd_polydye_set_fire_gap', 'polydye_set_fire_gap oid=%c words=%c'),
    (46, True, 'kl_cmd_polydye_query_fire_gap', 'polydye_query_fire_gap oid=%c'),
    (47, True, 'kl_cmd_polydye_query_boot', 'polydye_query_boot oid=%c'),
]
STRING_NAMES = [
    'KL_STR_COMMAND_REQUEST', 'KL_STR_INVALID_COMMAND', 'KL_STR_PARSER_ERROR', 'KL_STR_OIDS_ALLOCATED',
    'KL_STR_BAD_OID', 'KL_STR_CLEAR_NOT_SHUTDOWN', 'KL_STR_HOST_LOST', 'KL_STR_NO_OBJECT', 'KL_STR_PASS_MISSING',
    'KL_STR_PASS_LATE', 'KL_STR_PASS_FAR', 'KL_STR_PASS_QUEUE_FULL', 'KL_STR_PASS_ORDER', 'KL_STR_PASS_NOT_READY',
    'KL_STR_PASS_PERIOD', 'KL_STR_CART_MISMATCH', 'KL_STR_PLAYER_FAULT', 'KL_STR_LIVE_REFUSED', 'KL_STR_UPDATING',
    'KL_STR_TEMPLATE_REFUSED', 'KL_STR_PULSE_REFUSED', 'KL_STR_LEVEL_REFUSED', 'KL_STR_SPIT_REFUSED',
    'KL_STR_SPIT_RUNNING', 'KL_STR_CLOCK_REFUSED', 'KL_STR_BOOST_SETTLING', 'KL_STR_PULSE_TOO_LONG',
    'KL_STR_BOARD_RESTART', 'KL_STR_SPIT_PERIOD_REFUSED', 'KL_STR_SPIT_WARM_REFUSED', 'KL_STR_NO_FAULT',
    'KL_STR_FAULT_NOT_READY', 'KL_STR_FAULT_BUS_BUSY', 'KL_STR_FAULT_BUS_STUCK', 'KL_STR_FAULT_DISARMED',
    'KL_STR_FAULT_LATE', 'KL_STR_FAULT_CHECK', 'KL_STR_FAULT_DMA', 'KL_STR_FAULT_ATTACH',
    'KL_STR_SPIT_RANDOM_REFUSED', 'KL_STR_BUS_CLOCK_WRONG', 'KL_STR_FAULT_CLOCK', 'KL_STR_TEMPLATE_REMOVED',
    'KL_STR_CLOCK_REMOVED', 'KL_STR_SPIT_PATTERN_REMOVED', 'KL_STR_SPIT_EXT_REMOVED', 'KL_STR_PREWARM_REFUSED',
    'KL_STR_FIRE_GAP_REFUSED',
]
INT_CONSTANTS = [
    ('CLOCK_FREQ', 10000000), ('STATS_SUMSQ_BASE', 256), ('POLYDYE_NOZDATA_SIZE', 42), ('POLYDYE_BUS_HZ', 3333333),
    ('POLYDYE_PULSE_MIN', 3), ('POLYDYE_PULSE_MAX', 12), ('POLYDYE_PULSE_MAX_NS', 2900),
    ('POLYDYE_WARM_MAX_WORDS', 12), ('POLYDYE_WARM_MAX_NS', 2900), ('POLYDYE_WARM_MAX_DUTY_PPM', 5800),
    ('POLYDYE_WARM_MAX_MS', 30000), ('POLYDYE_STOCK_ONLY', 1), ('POLYDYE_SOFT_RESET', 1),
    ('POLYDYE_LEVEL_TIMEOUT', 300), ('POLYDYE_SPIT_HZ', 1000), ('POLYDYE_SPIT_MAX', 10000),
    ('POLYDYE_SPIT_PATTERNS', 6), ('POLYDYE_BUS_HZ_FAST_PCT', 5), ('POLYDYE_BUS_HZ_SLOW_PCT', 8),
    ('POLYDYE_BOOST_IDLE_S', 1800), ('POLYDYE_PREWARM_WORDS', 1), ('POLYDYE_FIRE_GAP_MAX', 48),
]

# Each of these, appended to the message list, must make the generator fail (4.5).
FAILURES = [
    ('malformed name', 'RESPONSES.append("Bad-name x=%u")'),
    ('malformed name 2', 'RESPONSES.append("9lives x=%u")'),
    ('parameter without =', 'RESPONSES.append("foo x%u")'),
    ('parameter without name', 'RESPONSES.append("foo =%u")'),
    ('parameter without %', 'RESPONSES.append("foo x=u")'),
    ('parameter used twice', 'RESPONSES.append("foo x=%u x=%u")'),
    ('empty format', 'RESPONSES.append("   ")'),
    ('non-string format', 'RESPONSES.append(5)'),
    ('unknown type %lu', 'RESPONSES.append("foo x=%lu")'),
    ('unknown type %d', 'COMMANDS.append(("foo x=%d", "kl_cmd_foo", 0))'),
    ('unknown type %.s', 'RESPONSES.append("foo x=%.s")'),
    ('wrong identify_response', 'RESPONSES[0] = "identify_response offset=%u data=%*s"'),
    ('identify_response not first', 'RESPONSES.insert(0, RESPONSES.pop(1))'),
    ('wrong identify', 'COMMANDS[0] = ("identify offset=%u count=%u", "kl_cmd_identify", IN_SHUTDOWN)'),
    ('identify not first', 'COMMANDS.insert(0, COMMANDS.pop(1))'),
    ('name in a response and a command', 'RESPONSES.append("get_clock")'),
    ('response name twice', 'RESPONSES.append("clock value=%u")'),
    ('command name twice', 'COMMANDS.append(("get_clock x=%u", "kl_cmd_get_clock2", 0))'),
    ('97 messages', 'RESPONSES.extend("filler_%d" % i for i in range(97 - len(RESPONSES) - len(COMMANDS)))'),
    ('command with %s', 'COMMANDS.append(("foo data=%s", "kl_cmd_foo", 0))'),
    ('command with %.*s', 'COMMANDS.append(("foo data=%.*s", "kl_cmd_foo", 0))'),
    ('command with %*s', 'COMMANDS.append(("foo data=%*s", "kl_cmd_foo", 0))'),
    ('command with 9 parameters',
     'COMMANDS.append(("foo a=%c b=%c c=%c d=%c e=%c f=%c g=%c h=%c i=%c", "kl_cmd_foo", 0))'),
    ('bad command flags', 'COMMANDS.append(("foo x=%c", "kl_cmd_foo", 2))'),
    ('bad handler name', 'COMMANDS.append(("foo x=%c", "kl-cmd-foo", 0))'),
    ('handler used twice', 'COMMANDS.append(("foo x=%c", "kl_cmd_get_clock", 0))'),
    ('bad command entry', 'COMMANDS.append(("foo x=%c", "kl_cmd_foo"))'),
    ('no CLOCK_FREQ', 'del CONSTANTS["CLOCK_FREQ"]'),
    ('string CLOCK_FREQ', 'CONSTANTS["CLOCK_FREQ"] = "10000000"'),
    ('bool CLOCK_FREQ', 'CONSTANTS["CLOCK_FREQ"] = True'),
    ('no MCU', 'del CONSTANTS["MCU"]'),
    ('integer MCU', 'CONSTANTS["MCU"] = 5'),
    ('no STATS_SUMSQ_BASE', 'del CONSTANTS["STATS_SUMSQ_BASE"]'),
    ('STATS_SUMSQ_BASE 128', 'CONSTANTS["STATS_SUMSQ_BASE"] = 128'),
    ('string STATS_SUMSQ_BASE', 'CONSTANTS["STATS_SUMSQ_BASE"] = "256"'),
    ('static string C name twice', 'STATIC_STRINGS.append(("KL_STR_COMMAND_REQUEST", "something new"))'),
    ('static string text twice', 'STATIC_STRINGS.append(("KL_STR_NEW", "Command request"))'),
    ('static string name with spaces', 'STATIC_STRINGS.append(("KL STR NEW", "something new"))'),
    ('static string name with a digit first', 'STATIC_STRINGS.append(("1KL_STR", "something new"))'),
    ('static string with a non-string text', 'STATIC_STRINGS.append(("KL_STR_NEW", 5))'),
    ('float constant', 'CONSTANTS["FOO"] = 1.5'),
    ('bool constant', 'CONSTANTS["FOO"] = False'),
    ('list constant', 'CONSTANTS["FOO"] = [1]'),
    ('None constant', 'CONSTANTS["FOO"] = None'),
    ('integer constant with a non-identifier name', 'CONSTANTS["FOO-BAR"] = 1'),
    ('integer constant over 64 bits', 'CONSTANTS["FOO"] = 1 << 63'),
    ('IN_SHUTDOWN not 1', 'IN_SHUTDOWN = 2'),
    ('no COMMANDS', 'del COMMANDS'),
    ('RESPONSES not a list', 'RESPONSES = "identify_response offset=%u data=%.*s"'),
    ('syntax error', 'RESPONSES = ['),
    ('exception', 'raise RuntimeError("boom")'),
]


def run_gen(spec, outdir, version='host-test', extra=(), dict_json=True, gen=GEN):
    args = [sys.executable, gen]
    if spec is not None:
        args += ['--spec', spec]
    if version is not None:
        args += ['--version', version]
    args += ['--out-c', os.path.join(outdir, 'kl_generated.c'), '--out-h', os.path.join(outdir, 'kl_generated.h')]
    if dict_json:
        args += ['--dict-json', os.path.join(outdir, 'kl_dict.json')]
    args += list(extra)
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def read(path, mode='r'):
    if 'b' in mode:
        with open(path, mode) as f:
            return f.read()
    with open(path, mode, encoding='utf-8', newline='') as f:
        return f.read()


def load_messages(path):
    ns = {}
    exec(compile(read(path, 'rb'), path, 'exec'), ns)
    return ns


def mutated_spec(name, code):
    path = os.path.join(SCRATCH, 'spec_%s.py' % re.sub(r'\W+', '_', name))
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(read(SPEC, 'r') + '\n' + code + '\n')
    return path


def parse_identify_data(c_source):
    size = int(re.search(r'const uint32_t kl_identify_size = (\d+)u;', c_source).group(1))
    body = re.search(r'const uint8_t kl_identify_data\[(\d+)\] = \{(.*?)\};', c_source, re.S)
    data = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', body.group(2)))
    return size, int(body.group(1)), data


class Generator(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = os.path.join(SCRATCH, 'ref')
        os.makedirs(cls.out)
        r = run_gen(SPEC, cls.out)
        if r.returncode != 0:
            raise AssertionError('generator failed: %s' % r.stderr.decode())
        cls.h = read(os.path.join(cls.out, 'kl_generated.h'))
        cls.c = read(os.path.join(cls.out, 'kl_generated.c'))
        cls.js = read(os.path.join(cls.out, 'kl_dict.json'), 'rb')
        cls.messages = load_messages(SPEC)

    def test_ids_match_appendix_a(self):
        d = json.loads(self.js.decode('ascii'))
        self.assertEqual(d['responses'], dict(RESPONSE_IDS))
        self.assertEqual(d['commands'], dict((fmt, i) for i, _, _, fmt in COMMAND_IDS))
        rsp = re.findall(r'\{ \.id = (\d+), \.nparams = (\d+), \.ptypes = \w+ \},  /\* (.*) \*/', self.c)
        self.assertEqual([(f, int(i)) for i, _, f in rsp], RESPONSE_IDS)
        cmd = re.findall(r'\{ \.id = (\d+), \.flags = (\w+), \.nparams = (\d+), \.ptypes = \w+, '
                         r'\.handler = (\w+) \},  /\* (.*) \*/', self.c)
        self.assertEqual([(int(i), fl == 'KL_FLAG_IN_SHUTDOWN', h, f) for i, fl, _, h, f in cmd], COMMAND_IDS)
        for i, _, n, _, f in cmd:
            self.assertEqual(int(n), len(f.split()) - 1)
        for i, (fmt, _) in enumerate(RESPONSE_IDS):
            name = fmt.split()[0].upper()
            self.assertIn('#define KL_RSP_%s (&kl_responses[%d])' % (name, i), self.h)
        prototypes = re.findall(r'^void (\w+)\(const uint32_t \*args\);$', self.h, re.M)
        self.assertEqual(prototypes, [h for _, _, h, _ in COMMAND_IDS])

    def test_header_symbols(self):
        self.assertRegex(self.h, r'#define KL_NUM_RESPONSES 17\n')
        self.assertRegex(self.h, r'#define KL_NUM_COMMANDS 31\n')
        self.assertRegex(self.h, r'#define KL_NUM_STATIC_STRINGS 49\n')
        self.assertRegex(self.h, r'#define KL_MAX_COMMAND_PARAMS 8\n')
        self.assertIn('#include "kl_types.h"', self.h)
        self.assertIn('#ifndef KL_GENERATED_H', self.h)
        strs = re.findall(r'^#define (KL_STR_\w+) (\d+)', self.h, re.M)
        self.assertEqual(strs, [(n, str(i + 1)) for i, n in enumerate(STRING_NAMES)])
        consts = re.findall(r'^#define KL_CONST_(\w+) (.*)$', self.h, re.M)
        self.assertEqual(consts, [(n, '%dLL' % v) for n, v in INT_CONSTANTS])
        self.assertNotIn('KL_CONST_MCU', self.h)
        for decl in ('extern const kl_response_t kl_responses[KL_NUM_RESPONSES];',
                     'extern const kl_command_t kl_commands[KL_NUM_COMMANDS];',
                     'extern const char *const kl_static_strings[KL_NUM_STATIC_STRINGS];',
                     'extern const uint8_t kl_identify_data[];', 'extern const uint32_t kl_identify_size;'):
            self.assertIn(decl, self.h)
        self.assertTrue(self.c.startswith('// Generated') and '#include "kl_generated.h"' in self.c)
        self.assertIn('    "none",\n', self.c)

    def test_line_endings(self):
        for name in ('kl_generated.c', 'kl_generated.h'):
            data = read(os.path.join(self.out, name), 'rb')
            self.assertNotIn(b'\r', data)
            self.assertTrue(data.endswith(b'\n'))
            data.decode('utf-8')

    def test_dictionary_json(self):
        d = json.loads(self.js.decode('ascii'))
        self.assertEqual(sorted(d), ['build_versions', 'commands', 'config', 'enumerations', 'responses', 'version'])
        self.assertEqual(d['build_versions'], 'polydye-firmware klipperlink')
        self.assertEqual(d['version'], 'host-test')
        self.assertEqual(d['config'], self.messages['CONSTANTS'])
        self.assertEqual(d['config']['CLOCK_FREQ'], 10000000)
        self.assertEqual(d['config']['MCU'], 'esp32s3-polydye')
        self.assertEqual(d['config']['STATS_SUMSQ_BASE'], 256)
        strings = self.messages['STATIC_STRINGS']
        self.assertEqual(d['enumerations'], {'static_string_id': dict((t, i + 1) for i, (_, t) in
                                                                      enumerate(strings))})
        self.assertNotIn('output', d)
        # Compact, keys sorted at every level, ASCII only, no trailing newline.
        self.assertEqual(self.js, json.dumps(d, sort_keys=True, separators=(',', ':')).encode('ascii'))
        self.assertNotIn(b' :', self.js)
        self.assertTrue(all(b < 0x80 for b in self.js))
        # An independent build of the expected bytes from the message list.
        m = self.messages
        expected = {
            'build_versions': 'polydye-firmware klipperlink',
            'commands': dict((c[0], 1 if i == 0 else len(m['RESPONSES']) + i) for i, c in enumerate(m['COMMANDS'])),
            'config': m['CONSTANTS'],
            'enumerations': {'static_string_id': dict((t, i + 1) for i, (_, t) in enumerate(m['STATIC_STRINGS']))},
            'responses': dict((r, 0 if i == 0 else i + 1) for i, r in enumerate(m['RESPONSES'])),
            'version': 'host-test',
        }
        self.assertEqual(self.js, json.dumps(expected, sort_keys=True, separators=(',', ':'),
                                             ensure_ascii=True).encode('ascii'))
        sys.stderr.write('\n  dictionary JSON: %d bytes, SHA-256 %s; compressed %d bytes\n'
                         % (len(self.js), hashlib.sha256(self.js).hexdigest(), len(zlib.compress(self.js, 9))))

    def test_identify_data(self):
        size, array_len, data = parse_identify_data(self.c)
        self.assertEqual(size, array_len)
        self.assertEqual(size, len(data))
        self.assertEqual(data[0], 0x78)
        self.assertEqual(zlib.decompress(data), self.js)
        self.assertEqual(data, zlib.compress(self.js, 9))

    def test_static_strings(self):
        body = re.search(r'kl_static_strings\[KL_NUM_STATIC_STRINGS\] = \{\n(.*?)\n\};', self.c, re.S).group(1)
        literals = re.findall(r'^    "((?:[^"\\]|\\.)*)",', body, re.M)
        texts = ['none'] + [t for _, t in self.messages['STATIC_STRINGS']]
        self.assertEqual(len(literals), len(texts))
        for lit, text in zip(literals, texts):
            self.assertEqual(lit.replace('\\?', '?').replace('\\"', '"').replace('\\\\', '\\'), text)

    def test_twice_touches_nothing(self):
        out = os.path.join(SCRATCH, 'twice')
        os.makedirs(out)
        self.assertEqual(run_gen(SPEC, out).returncode, 0)
        names = ('kl_generated.c', 'kl_generated.h', 'kl_dict.json')
        old = 1000000000
        for name in names:
            os.utime(os.path.join(out, name), (old, old))
        self.assertEqual(run_gen(SPEC, out).returncode, 0)
        for name in names:
            self.assertEqual(int(os.stat(os.path.join(out, name)).st_mtime), old, name)
        self.assertEqual(sorted(os.listdir(out)), sorted(names))
        # A new version changes the C file and the JSON, not the header.
        self.assertEqual(run_gen(SPEC, out, version='other').returncode, 0)
        self.assertEqual(int(os.stat(os.path.join(out, 'kl_generated.h')).st_mtime), old)
        self.assertNotEqual(int(os.stat(os.path.join(out, 'kl_generated.c')).st_mtime), old)
        self.assertEqual(json.loads(read(os.path.join(out, 'kl_dict.json')))['version'], 'other')
        # A damaged output is rewritten; the others stay untouched.
        with open(os.path.join(out, 'kl_generated.h'), 'w') as f:
            f.write('damaged\n')
        os.utime(os.path.join(out, 'kl_generated.c'), (old, old))
        self.assertEqual(run_gen(SPEC, out, version='other').returncode, 0)
        self.assertEqual(read(os.path.join(out, 'kl_generated.h')), self.h)
        self.assertEqual(int(os.stat(os.path.join(out, 'kl_generated.c')).st_mtime), old)

    def test_defaults(self):
        # --spec defaults to kl_messages.py next to gen_dict.py, --version to "unknown"; --dict-json is optional.
        d = os.path.join(SCRATCH, 'defaults')
        os.makedirs(d)
        shutil.copy(GEN, os.path.join(d, 'gen_dict.py'))
        shutil.copy(SPEC, os.path.join(d, 'kl_messages.py'))
        r = run_gen(None, d, version=None, dict_json=False, gen=os.path.join(d, 'gen_dict.py'))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(d, 'kl_generated.h')), self.h)
        size, _, data = parse_identify_data(read(os.path.join(d, 'kl_generated.c')))
        self.assertEqual(json.loads(zlib.decompress(data).decode('ascii'))['version'], 'unknown')
        self.assertFalse(os.path.exists(os.path.join(d, 'kl_dict.json')))

    def test_failures_write_nothing(self):
        for index, (name, code) in enumerate(FAILURES):
            with self.subTest(name):
                spec = mutated_spec('fail_%02d' % index, code)
                fresh = os.path.join(SCRATCH, 'fail_%02d' % index)
                os.makedirs(fresh)
                r = run_gen(spec, fresh)
                self.assertNotEqual(r.returncode, 0)
                self.assertTrue(r.stderr.strip())
                self.assertEqual(os.listdir(fresh), [])
                # Existing outputs stay as they were.
                for f in ('kl_generated.c', 'kl_generated.h', 'kl_dict.json'):
                    with open(os.path.join(fresh, f), 'w') as fh:
                        fh.write('old')
                r = run_gen(spec, fresh)
                self.assertNotEqual(r.returncode, 0)
                for f in ('kl_generated.c', 'kl_generated.h', 'kl_dict.json'):
                    self.assertEqual(read(os.path.join(fresh, f)), 'old')
                self.assertEqual(len(os.listdir(fresh)), 3)

    def test_missing_spec_and_bad_arguments(self):
        out = os.path.join(SCRATCH, 'missing')
        os.makedirs(out)
        self.assertNotEqual(run_gen(os.path.join(SCRATCH, 'no_such_file.py'), out).returncode, 0)
        r = subprocess.run([sys.executable, GEN, '--spec', SPEC], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(os.listdir(out), [])

    def test_accepted_edge_cases(self):
        # Exactly 96 messages; another string constant; a negative and a 64-bit integer constant.
        code = '\n'.join([
            'RESPONSES.extend("filler_%d" % i for i in range(96 - len(RESPONSES) - len(COMMANDS)))',
            'CONSTANTS["SERIAL_NAME"] = "x"',
            'CONSTANTS["NEGATIVE"] = -5',
            'CONSTANTS["BIG"] = (1 << 63) - 1',
            'CONSTANTS["SMALLEST"] = -(1 << 63)',
        ])
        out = os.path.join(SCRATCH, 'edge')
        os.makedirs(out)
        r = run_gen(mutated_spec('edge', code), out)
        self.assertEqual(r.returncode, 0, r.stderr)
        h = read(os.path.join(out, 'kl_generated.h'))
        self.assertIn('#define KL_NUM_RESPONSES 65\n', h)
        self.assertIn('#define KL_CONST_NEGATIVE (-5LL)\n', h)
        self.assertIn('#define KL_CONST_BIG 9223372036854775807LL\n', h)
        self.assertIn('#define KL_CONST_SMALLEST (-9223372036854775807LL - 1)\n', h)
        self.assertNotIn('SERIAL_NAME', h)
        d = json.loads(read(os.path.join(out, 'kl_dict.json')))
        self.assertEqual(max(d['responses'].values()), 65)
        self.assertEqual(max(d['commands'].values()), 95)
        self.assertEqual(d['config']['SERIAL_NAME'], 'x')

    @unittest.skipUnless(shutil.which('gcc'), 'needs gcc')
    def test_c_escaping_compiles(self):
        # Awkward texts must survive as C literals (no trigraphs, comments or escapes going wrong) and as JSON.
        texts = ['quote " back\\slash', 'trigraph ??/ ??= ??) end', 'comment */ /* inside', 'line\nbreak\ttab',
                 'caf\u00e9 \u2603 \U0001F600', 'octal \x01\x7f then 7', '%s %d %%']
        code = '\n'.join('STATIC_STRINGS.append(("KL_STR_WEIRD_%d", %r))' % (i, t) for i, t in enumerate(texts))
        code += '\nCONSTANTS["MCU"] = "mcu \\u00e9 */"'
        out = os.path.join(SCRATCH, 'escape')
        os.makedirs(out)
        r = run_gen(mutated_spec('escape', code), out, version='v "1" ??/ \u00e9')
        self.assertEqual(r.returncode, 0, r.stderr)
        js = read(os.path.join(out, 'kl_dict.json'), 'rb')
        self.assertTrue(all(b < 0x80 for b in js))
        d = json.loads(js.decode('ascii'))
        for i, t in enumerate(texts):
            self.assertEqual(d['enumerations']['static_string_id'][t], 49 + i)
        handlers = re.findall(r'^void (\w+)\(const uint32_t \*args\);$', read(os.path.join(out, 'kl_generated.h')),
                              re.M)
        main_c = os.path.join(out, 'main.c')
        with open(main_c, 'w') as f:
            f.write('#include <stdio.h>\n#include "kl_generated.h"\n')
            for h in handlers:
                f.write('void %s(const uint32_t *args) { (void)args; }\n' % h)
            f.write('int main(void) {\n'
                    '    for (int i = 0; i < KL_NUM_STATIC_STRINGS; i++) printf("%s%c", kl_static_strings[i], 0);\n'
                    '    fwrite(kl_identify_data, 1, kl_identify_size, stderr);\n'
                    '    return 0;\n}\n')
        exe = os.path.join(out, 'escape_test')
        cc = subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wtrigraphs', '-I', INCLUDE,
                             '-I', out, '-o', exe, main_c, os.path.join(out, 'kl_generated.c')],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(cc.returncode, 0, cc.stderr.decode())
        run = subprocess.run([exe], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        printed = run.stdout.split(b'\0')[:-1]
        expected = ['none'] + [t for _, t in self.messages['STATIC_STRINGS']] + texts
        self.assertEqual(printed, [t.encode('utf-8') for t in expected])
        self.assertEqual(zlib.decompress(run.stderr), js)


def main():
    global SPEC
    args = sys.argv[1:]
    if '--spec' in args:
        i = args.index('--spec')
        SPEC = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    else:
        for candidate in (os.path.join(ROOT, 'kl_messages.py'), os.path.join(ROOT, '..', 'inputs', 'kl_messages.py')):
            if os.path.exists(candidate):
                SPEC = os.path.abspath(candidate)
                break
    if SPEC is None:
        sys.exit('test_gen_dict.py: no message list; pass --spec PATH')
    shutil.rmtree(SCRATCH, ignore_errors=True)
    os.makedirs(SCRATCH)
    unittest.main(argv=[sys.argv[0]] + args, verbosity=2)


if __name__ == '__main__':
    main()
