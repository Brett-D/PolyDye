#!/usr/bin/env python3
# Generates the klipperlink dispatch tables (kl_generated.c / kl_generated.h) and the Klipper data dictionary
# from the message list (kl_messages.py).
#
#   python3 gen_dict.py [--spec PATH] [--version VER] --out-c PATH --out-h PATH [--dict-json PATH]
#
# Python 3 standard library only. Every output file is written only when its content changes, so running the
# generator at each CMake configure doesn't trigger rebuilds. On any validation error nothing is written.
#
# This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).

import argparse
import json
import os
import re
import sys
import zlib

MESSAGE_NAME_RE = re.compile(r'[a-z_][a-z0-9_]*\Z')
PARAM_NAME_RE = re.compile(r'[A-Za-z_][A-Za-z0-9_]*\Z')
C_IDENT_RE = re.compile(r'[A-Za-z_][A-Za-z0-9_]*\Z')

# Format type -> C parameter code (kl_types.h).
PARAM_CODES = {
    '%u': 'KL_PARAM_U32',
    '%i': 'KL_PARAM_I32',
    '%hu': 'KL_PARAM_U16',
    '%hi': 'KL_PARAM_I16',
    '%c': 'KL_PARAM_BYTE',
    '%s': 'KL_PARAM_STRING',
    '%.*s': 'KL_PARAM_BUFFER',
    '%*s': 'KL_PARAM_BUFFER',
}
INTEGER_TYPES = ('%u', '%i', '%hu', '%hi', '%c')

IDENTIFY_RESPONSE_FORMAT = 'identify_response offset=%u data=%.*s'
IDENTIFY_FORMAT = 'identify offset=%u count=%c'
MAX_MESSAGES = 96            # every id stays below 96: a one-byte VLQ
MAX_COMMAND_PARAMS = 8       # KL_MAX_COMMAND_PARAMS
STATS_SUMSQ_BASE = 256
BUILD_VERSIONS = 'polydye-firmware klipperlink'
INT64_MIN = -(1 << 63)
INT64_MAX = (1 << 63) - 1


class GenError(Exception):
    pass


class Message(object):
    def __init__(self, fmt, name, params):
        self.fmt = fmt
        self.name = name
        self.params = params      # [(param name, %type)]
        self.msgid = None
        self.handler = None
        self.flags = 0


def load_spec(path):
    try:
        with open(path, 'rb') as f:
            source = f.read()
    except OSError as e:
        raise GenError('cannot read message list %s: %s' % (path, e))
    namespace = {'__name__': 'kl_messages', '__file__': path}
    try:
        exec(compile(source, path, 'exec'), namespace)
    except Exception as e:
        raise GenError('%s: %s: %s' % (path, type(e).__name__, e))
    return namespace


def is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def parse_format(fmt, where):
    if not isinstance(fmt, str):
        raise GenError('%s: a format must be a string, not %r' % (where, fmt))
    tokens = fmt.split()
    if not tokens:
        raise GenError('%s: empty format' % where)
    name = tokens[0]
    if not MESSAGE_NAME_RE.match(name):
        raise GenError('%s: malformed message name %r in format %r' % (where, name, fmt))
    params = []
    seen = set()
    for token in tokens[1:]:
        pname, eq, ptype = token.partition('=')
        if not eq or not PARAM_NAME_RE.match(pname) or not ptype.startswith('%'):
            raise GenError('%s: malformed parameter %r in format %r (expected name=%%type)' % (where, token, fmt))
        if ptype not in PARAM_CODES:
            raise GenError('%s: unknown parameter type %r in format %r' % (where, ptype, fmt))
        if pname in seen:
            raise GenError('%s: parameter %r used twice in format %r' % (where, pname, fmt))
        seen.add(pname)
        params.append((pname, ptype))
    return Message(fmt, name, params)


def require_sequence(spec, attr):
    if attr not in spec:
        raise GenError('the message list has no %s' % attr)
    value = spec[attr]
    if not isinstance(value, (list, tuple)):
        raise GenError('%s must be a list' % attr)
    return value


def validate(spec):
    """Checks the message list and assigns message ids. Returns (responses, commands, strings, constants)."""
    if 'IN_SHUTDOWN' not in spec:
        raise GenError('the message list has no IN_SHUTDOWN')
    in_shutdown = spec['IN_SHUTDOWN']
    if not is_int(in_shutdown) or in_shutdown != 1:
        raise GenError('IN_SHUTDOWN must be 1, not %r' % (in_shutdown,))

    responses = []
    for i, fmt in enumerate(require_sequence(spec, 'RESPONSES')):
        responses.append(parse_format(fmt, 'RESPONSES[%d]' % i))

    commands = []
    handlers = set()
    for i, entry in enumerate(require_sequence(spec, 'COMMANDS')):
        where = 'COMMANDS[%d]' % i
        if not isinstance(entry, (list, tuple)) or len(entry) != 3:
            raise GenError('%s: expected (format, handler, flags), got %r' % (where, entry))
        fmt, handler, flags = entry
        msg = parse_format(fmt, where)
        if not isinstance(handler, str) or not C_IDENT_RE.match(handler):
            raise GenError('%s: handler %r is not a C identifier' % (where, handler))
        if handler in handlers:
            raise GenError('%s: handler %s is used by two commands' % (where, handler))
        handlers.add(handler)
        if not is_int(flags) or flags not in (0, in_shutdown):
            raise GenError('%s: flags must be 0 or IN_SHUTDOWN, not %r' % (where, flags))
        for pname, ptype in msg.params:
            if ptype not in INTEGER_TYPES:
                raise GenError('%s: command parameter %s=%s is not an integer' % (where, pname, ptype))
        if len(msg.params) > MAX_COMMAND_PARAMS:
            raise GenError('%s: %s has %d parameters, more than %d'
                           % (where, msg.name, len(msg.params), MAX_COMMAND_PARAMS))
        msg.handler = handler
        msg.flags = flags
        commands.append(msg)

    if not responses or responses[0].fmt != IDENTIFY_RESPONSE_FORMAT:
        raise GenError('RESPONSES[0] must be exactly %r' % IDENTIFY_RESPONSE_FORMAT)
    if not commands or commands[0].fmt != IDENTIFY_FORMAT:
        raise GenError('COMMANDS[0] must be exactly %r' % IDENTIFY_FORMAT)

    names = set()
    for msg in responses + commands:
        if msg.name in names:
            raise GenError('message name %r is used twice' % msg.name)
        names.add(msg.name)

    total = len(responses) + len(commands)
    if total > MAX_MESSAGES:
        raise GenError('%d messages; at most %d fit in one-byte message ids' % (total, MAX_MESSAGES))

    # identify_response 0, identify 1, then the other responses and the other commands in list order.
    responses[0].msgid = 0
    commands[0].msgid = 1
    next_id = 2
    for msg in responses[1:] + commands[1:]:
        msg.msgid = next_id
        next_id += 1

    strings = []
    cnames = set()
    texts = set()
    for i, entry in enumerate(require_sequence(spec, 'STATIC_STRINGS')):
        where = 'STATIC_STRINGS[%d]' % i
        if not isinstance(entry, (list, tuple)) or len(entry) != 2:
            raise GenError('%s: expected (C name, text), got %r' % (where, entry))
        cname, text = entry
        if not isinstance(cname, str) or not C_IDENT_RE.match(cname):
            raise GenError('%s: C name %r is not a C identifier' % (where, cname))
        if not isinstance(text, str):
            raise GenError('%s: text %r is not a string' % (where, text))
        if cname in cnames:
            raise GenError('%s: C name %s is used twice' % (where, cname))
        if text in texts:
            raise GenError('%s: text %r is used twice' % (where, text))
        cnames.add(cname)
        texts.add(text)
        strings.append((cname, text))

    if 'CONSTANTS' not in spec:
        raise GenError('the message list has no CONSTANTS')
    raw_constants = spec['CONSTANTS']
    if not isinstance(raw_constants, dict):
        raise GenError('CONSTANTS must be a dict')
    constants = []
    for name, value in raw_constants.items():
        if not isinstance(name, str):
            raise GenError('constant name %r is not a string' % (name,))
        if is_int(value):
            if not C_IDENT_RE.match(name):
                raise GenError('integer constant %r: the name must be a C identifier (KL_CONST_ macro)' % name)
            if not INT64_MIN <= value <= INT64_MAX:
                raise GenError('integer constant %s=%d does not fit in 64 bits' % (name, value))
            constants.append((name, int(value)))
        elif isinstance(value, str):
            constants.append((name, str(value)))
        else:
            raise GenError('constant %s=%r is neither an integer nor a string' % (name, value))
    const_map = dict(constants)
    if not is_int(const_map.get('CLOCK_FREQ')):
        raise GenError('CONSTANTS needs an integer CLOCK_FREQ')
    if not isinstance(const_map.get('MCU'), str):
        raise GenError('CONSTANTS needs a string MCU')
    if 'STATS_SUMSQ_BASE' not in const_map:
        raise GenError('CONSTANTS needs STATS_SUMSQ_BASE')
    if not is_int(const_map['STATS_SUMSQ_BASE']) or const_map['STATS_SUMSQ_BASE'] != STATS_SUMSQ_BASE:
        raise GenError('STATS_SUMSQ_BASE must be %d, not %r' % (STATS_SUMSQ_BASE, const_map['STATS_SUMSQ_BASE']))

    return responses, commands, strings, constants


def dictionary_json(responses, commands, strings, constants, version):
    data = {
        'build_versions': BUILD_VERSIONS,
        'commands': dict((m.fmt, m.msgid) for m in commands),
        'config': dict(constants),
        'enumerations': {'static_string_id': dict((text, i + 1) for i, (_, text) in enumerate(strings))},
        'responses': dict((m.fmt, m.msgid) for m in responses),
        'version': version,
    }
    return json.dumps(data, sort_keys=True, separators=(',', ':'), ensure_ascii=True).encode('ascii')


def c_escape(text):
    """The body of a C string literal for text (UTF-8). '?' is escaped so no trigraph can form."""
    out = []
    for b in text.encode('utf-8'):
        if b == 0x22:
            out.append('\\"')
        elif b == 0x5C:
            out.append('\\\\')
        elif b == 0x3F:
            out.append('\\?')
        elif 0x20 <= b < 0x7F:
            out.append(chr(b))
        else:
            out.append('\\%03o' % b)
    return ''.join(out)


def c_comment(text):
    return c_escape(text).replace('*/', '* /').replace('/*', '/ *')


def c_int64(value):
    if value == INT64_MIN:
        return '(-9223372036854775807LL - 1)'
    if value < 0:
        return '(%dLL)' % value
    return '%dLL' % value


def pad(left, width):
    return left + ' ' * max(1, width - len(left))


def generate_header(responses, commands, strings, constants, spec_name):
    lines = []
    w = lines.append
    w('// Generated by gen_dict.py from %s. Do not edit.' % c_comment(spec_name))
    w('#ifndef KL_GENERATED_H')
    w('#define KL_GENERATED_H')
    w('')
    w('#include <stdint.h>')
    w('#include "kl_types.h"')
    w('')
    w('#ifdef __cplusplus')
    w('extern "C" {')
    w('#endif')
    w('')
    w('// Shutdown reasons (static_string_id): indexes into kl_static_strings[]; 0 is the placeholder "none".')
    for i, (cname, text) in enumerate(strings):
        w('%s/* %s */' % (pad('#define %s %d' % (cname, i + 1), 48), c_comment(text)))
    w('')
    w('// Responses, for kl_sendf().')
    for i, msg in enumerate(responses):
        w('%s/* id %d */' % (pad('#define KL_RSP_%s (&kl_responses[%d])' % (msg.name.upper(), i), 56), msg.msgid))
    w('')
    w('// Integer constants of the data dictionary.')
    for name, value in constants:
        if is_int(value):
            w('#define KL_CONST_%s %s' % (name, c_int64(value)))
    w('')
    w('#define KL_NUM_RESPONSES %d' % len(responses))
    w('#define KL_NUM_COMMANDS %d' % len(commands))
    w('#define KL_NUM_STATIC_STRINGS %d' % (len(strings) + 1))
    w('#define KL_MAX_COMMAND_PARAMS %d' % MAX_COMMAND_PARAMS)
    w('')
    w('extern const kl_response_t kl_responses[KL_NUM_RESPONSES];')
    w('extern const kl_command_t kl_commands[KL_NUM_COMMANDS];')
    w('extern const char *const kl_static_strings[KL_NUM_STATIC_STRINGS];')
    w('extern const uint8_t kl_identify_data[];      // the zlib-compressed data dictionary')
    w('extern const uint32_t kl_identify_size;       // its length in bytes')
    w('')
    w('// Command handlers.')
    for msg in commands:
        w('void %s(const uint32_t *args);' % msg.handler)
    w('')
    w('#ifdef __cplusplus')
    w('}')
    w('#endif')
    w('')
    w('#endif // KL_GENERATED_H')
    return ('\n'.join(lines) + '\n').encode('utf-8')


def ptypes_array(prefix, msg):
    return 'kl_pt_%s_%s' % (prefix, msg.name)


def generate_source(responses, commands, strings, compressed, version, spec_name):
    lines = []
    w = lines.append
    w('// Generated by gen_dict.py from %s (dictionary version "%s"). Do not edit.'
      % (c_comment(spec_name), c_comment(version)))
    w('#include "kl_generated.h"')
    w('')
    w('// Parameter types, in format order.')
    for prefix, group in (('r', responses), ('c', commands)):
        for msg in group:
            if msg.params:
                codes = ', '.join(PARAM_CODES[ptype] for _, ptype in msg.params)
                w('static const uint8_t %s[%d] = { %s };' % (ptypes_array(prefix, msg), len(msg.params), codes))
    w('')
    w('const kl_response_t kl_responses[KL_NUM_RESPONSES] = {')
    for msg in responses:
        ptypes = ptypes_array('r', msg) if msg.params else 'NULL'
        w('    { .id = %d, .nparams = %d, .ptypes = %s },  /* %s */'
          % (msg.msgid, len(msg.params), ptypes, c_comment(msg.fmt)))
    w('};')
    w('')
    w('const kl_command_t kl_commands[KL_NUM_COMMANDS] = {')
    for msg in commands:
        ptypes = ptypes_array('c', msg) if msg.params else 'NULL'
        flags = 'KL_FLAG_IN_SHUTDOWN' if msg.flags else '0'
        w('    { .id = %d, .flags = %s, .nparams = %d, .ptypes = %s, .handler = %s },  /* %s */'
          % (msg.msgid, flags, len(msg.params), ptypes, msg.handler, c_comment(msg.fmt)))
    w('};')
    w('')
    w('const char *const kl_static_strings[KL_NUM_STATIC_STRINGS] = {')
    w('    "none",')
    for cname, text in strings:
        w('    "%s",  /* %s */' % (c_escape(text), cname))
    w('};')
    w('')
    w('const uint32_t kl_identify_size = %du;' % len(compressed))
    w('const uint8_t kl_identify_data[%d] = {' % len(compressed))
    for i in range(0, len(compressed), 16):
        w('    ' + ' '.join('0x%02x,' % b for b in bytearray(compressed[i:i + 16])))
    w('};')
    return ('\n'.join(lines) + '\n').encode('utf-8')


def generate(spec, version, spec_name):
    responses, commands, strings, constants = validate(spec)
    js = dictionary_json(responses, commands, strings, constants, version)
    compressed = zlib.compress(js, 9)
    header = generate_header(responses, commands, strings, constants, spec_name)
    source = generate_source(responses, commands, strings, compressed, version, spec_name)
    return header, source, js


def write_if_changed(path, data):
    try:
        with open(path, 'rb') as f:
            if f.read() == data:
                return False
    except OSError:
        pass
    directory = os.path.dirname(os.path.abspath(path))
    os.makedirs(directory, exist_ok=True)
    tmp = path + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(data)
    os.replace(tmp, path)
    return True


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser(description='Generate the klipperlink tables and data dictionary.')
    parser.add_argument('--spec', default=os.path.join(here, 'kl_messages.py'),
                        help='the message list (default: kl_messages.py next to this script)')
    parser.add_argument('--version', default='unknown', help='the dictionary\'s "version"')
    parser.add_argument('--out-c', required=True, help='the generated C file (kl_generated.c)')
    parser.add_argument('--out-h', required=True, help='the generated header (kl_generated.h)')
    parser.add_argument('--dict-json', help='also write the uncompressed dictionary JSON here')
    args = parser.parse_args(argv)

    try:
        spec = load_spec(args.spec)
        header, source, js = generate(spec, args.version, os.path.basename(args.spec))
    except GenError as e:
        sys.stderr.write('gen_dict.py: error: %s\n' % e)
        return 1

    outputs = [(args.out_h, header), (args.out_c, source)]
    if args.dict_json:
        outputs.append((args.dict_json, js))
    try:
        for path, data in outputs:
            write_if_changed(path, data)
    except OSError as e:
        sys.stderr.write('gen_dict.py: error: %s\n' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
